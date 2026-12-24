// SPDX-License-Identifier: MIT
//
// Droplet: derived flow, deadband, freshness and the per-interval ΔP (FR-FL1 to FR-FL5, FR-FC1,
// FR-FC2; contract §3.5 `interval`, §3.7 `droplet`).
//
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// The comms task parses each message with parse() and queues it. logic/controller does the rest,
// from the logic task under its mutex, only while the `droplet` feature measures: link() and message()
// for what has come in, then tick() each logic tick, before sensors/pump and sensors/pressure. It
// calls stop() at the change to `off`.
//
// - **A volume belongs to the time since the message before it** (FR-FL3), so a message whose
//   predecessor is unknown gives no flow: the first after a start, a reconnect, a lapse of
//   freshness, or a message that was dropped or unreadable. It starts the next interval.
// - **Droplet's cadence is 5 s at the fastest.** Messages closer than kMinIntervalMs were held up on the
//   way: they're joined to the interval before, whose flow is then right again, but never
//   qualifying. The same payload twice within that time is a repeat, and is ignored.
// - **Qualifying** (FR-FC2) needs pressures that are steady for a draw. FR-P7's `stable` can't be used:
//   1 gpm moves the tank by 3 to 4 psi a minute. The rule here, at every tick of the interval:
//   both channels within kMaxSlope, which the largest draw recorded (5.45 gpm, about 0.35 psi/s)
//   keeps to, and ΔP within kMaxDpSlope. The tank moves both channels alike, so ΔP's slope
//   shows only a change of flow or a disturbance. The slopes cover p_window_s (FR-P5), so a
//   sample also waits for a change of flow to leave that window.
//
// **What others read. FROZEN by FW-33**: logic/leaks (FW-16) and sensors/pressure are built to it.
// - `fresh` is the only test of whether Droplet can be trusted (FR-FL5): 1 only while `health` came
//   within 5 s and `state` within 45 s, 0 once either is late, -1 while the feature is off or
//   nothing has arrived since it was switched on or the broker link came back.
// - `flow_gpm` is a number only while `fresh` is 1, and NaN otherwise: never a last known value, and
//   never 0 for unknown. It's volume over the time since the last message (FR-FL3), and exactly 0
//   below `flow_deadband_gpm` (FR-FL4), negative deltas included. So "no flow" is `flow_gpm == 0`,
//   which is false for NaN.
// - `interval` is the last completed one, and stays when Droplet goes stale. `seq` 0: none yet.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"

namespace aqualink::droplet {

// The time between two `state` messages (contract §3.5).
struct Interval {
  uint32_t seq        = 0;     // 1 for the first since boot; 0: none yet
  int64_t  end_unix_s = 0;     // 0: wall clock unknown
  float    dur_s      = NAN;
  float    flow_gpm   = NAN;   // derived
  float    dp_mean_psi = NAN;  // NaN if ΔP wasn't valid throughout
  bool     qualifying = false;  // FR-FC2
};

struct View {
  int8_t   fresh        = -1;   // 1, 0, or -1 unknown
  int32_t  state_age_s  = -1;   // -1: none received
  int32_t  health_age_s = -1;
  float    flow_gpm     = NAN;
  Interval interval{};
};

// The topics' prefix, "droplet-<id>" (FR-FL1). Set at build time: there's no setting for it yet.
#ifndef AQUALINK_DROPLET_PREFIX
#define AQUALINK_DROPLET_PREFIX "droplet-49B0"
#endif
inline constexpr char kPrefix[] = AQUALINK_DROPLET_PREFIX;

inline constexpr size_t   kMaxPayload    = 256;
inline constexpr uint32_t kHealthFreshMs = 5000;   // FR-FL5
inline constexpr uint32_t kStateFreshMs  = 45000;
inline constexpr uint32_t kMinIntervalMs = 3000;
inline constexpr float    kMaxSlope      = 0.5f;   // psi/s, each channel
inline constexpr float    kMaxDpSlope    = 0.1f;   // psi/s
inline constexpr float    kMlPerGal      = 3785.4118f;

enum class Kind : uint8_t {
  Online, Offline,  // `health`
  State,
  Bad,  // a `state` that can't be read: its volume is lost
};

// Fixed size: it goes through a queue.
struct Message {
  Kind     kind      = Kind::Bad;
  uint32_t link      = 0;  // the subscription it came in on, see Monitor::link()
  uint32_t t_ms      = 0;  // arrival, on the logic tick's millisecond clock
  float    volume_ml = 0;  // since the message before. Negative at times when idle
  float    flow_lpm  = 0;  // a point sample: only tells a repeat from a new message
};

// True if `topic` is one of the two under kPrefix.
bool is_topic(const char* topic);
// Reads one message; the caller fills `link` and `t_ms`. False: nothing to pass on. That's another
// topic, a retained message, which has no known age, or an unknown `health`.
// `len` over kMaxPayload is Bad, and `p` isn't read then.
bool parse(const char* topic, const uint8_t* p, size_t len, bool retained, Message* out);

struct Inputs {
  uint32_t t_ms     = 0;
  float    dp_psi   = NAN;  // offset applied; NaN while ΔP isn't valid or `pressure` is off
  float    p1_slope = NAN;  // psi/s (FR-P5); NaN while unknown
  float    p2_slope = NAN;
};

class Monitor {
 public:
  explicit Monitor(const config::Config& cfg) : cfg_(cfg) {}

  // The current subscription's number, which goes up with each one. A new one forgets every
  // message before it but keeps the last interval, and a message from an older one is ignored.
  void link(uint32_t n);
  void message(const Message& m, clock::Now now);
  void tick(const Inputs& in, clock::Now now);
  void stop(clock::Now now);  // the feature went off: forget everything
  View view() const { return view_; }

 private:
  // What one interval adds up to.
  struct Span {
    uint64_t start   = 0;
    double   ml      = 0;
    double   dp_sum  = 0;
    uint32_t dp_n    = 0;
    bool     dp_ok   = true;  // ΔP valid at every tick
    bool     steady  = true;  // the slope limits held at every tick
  };
  uint64_t at(uint32_t t_ms);  // the 64-bit time of a 32-bit reading, which may be a little old
  void     forget();
  void     breakChain();
  void     onState(const Message& m, uint64_t t, clock::Now now);
  bool     healthLate(uint64_t t) const;
  bool     stateLate(uint64_t t) const;

  const config::Config& cfg_;
  View     view_{};
  bool     started_ = false;
  uint64_t t_       = 0;  // extends the 32-bit clock, so an old age never wraps to a fresh one
  uint32_t link_    = 0;
  uint32_t seq_     = 0;  // goes on through stop(): HA tells intervals apart by it

  bool     have_health_ = false, have_state_ = false;
  bool     offline_     = false;
  uint64_t health_at_   = 0, state_at_ = 0;
  uint64_t first_at_    = 0;      // the first message of either kind
  bool     chained_     = false;  // state_at_ is where the next message's volume starts
  bool     have_last_   = false;  // last_ is the interval that ended at state_at_
  Span     cur_, last_;
  float    raw_gpm_     = NAN;    // before the deadband
  float    last_ml_     = 0, last_lpm_ = 0;
};

// Line `i` of `droplet show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::droplet

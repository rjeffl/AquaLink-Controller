// SPDX-License-Identifier: MIT
//
// Mains sense, the mains-loss decision, ride-through timing, enclosure temperature and supply
// voltage (FR-PW1 to FR-PW7; contract §3.6). Task FW-15, in FW-33's slot. SAFETY-CRITICAL: its
// decision closes the valve and cuts UV, and the end of it lets `auto` bring them back.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). It decides and moves nothing: shutdown() reaches
// logic/interlock only through Controller::requestMainsLoss(), and only with `mains` at `on`. The
// interlock does the closing, the recovery, the minimum off-time and the latches.
//
// logic/controller calls it, from the logic task under its mutex: begin() once at boot, board() for each
// reading of the board's sensors and tick() each logic tick while the `mains` feature measures, stop()
// at the change to `off`, forget() for the bench data reset (FR-C9), flush() before a planned restart.
//
// **An outage** starts at the first tick that reads DI 3 absent. It ends once DI 3 has read present for
// kRestoreMs without a break. Until then a return is only a flicker.
// - **Time absent** counts only while DI 3 reads absent. A shorter return pauses it and doesn't start it
//   again, so mains that flaps can't put off the shutdown for ever.
// - **Unknown** (DI 3 invalid) is neither: it doesn't add to the time absent, start or end an outage,
//   fire the shutdown or count towards a return. A shutdown in force stays in force.
// - **Generator failure** (FR-PW2): time absent reaches `mains_alert_s`.
//
// **The shutdown** (FR-PW4) fires when the time absent reaches `mains_loss_delay_s`, at a tick that
// reads absent, with `mains` at `on`. It then holds until the outage ends, so a return just as it fires
// can't turn it into a pulse, and the lamp isn't struck on mains that may go again. The next time
// starts from zero.
// - **`mains` leaves `on`:** it ends at once, and the interlock recovers as from any other. At `observe`
//   the outage goes on being timed, and the alert is listed as log-only and says nothing was closed.
// - **`mains` turns `on` with mains already out:** from `observe` the time so far counts, so past the
//   delay it fires at the next tick. From `off` nothing was timed, so it waits the whole delay.
// - **A reset with mains out** starts the time again from the first valid reading, so the UPS carries
//   the load for at most one more delay per reset. The crash-loop guard (FR-A8) bounds the resets.
// - **A reset with a shutdown in force:** it's in flash, so it's still in force at the first evaluation,
//   and it ends as above. Otherwise `auto` could power UV after `uv_min_off_s`, before the delay had
//   passed again. A boot that holds UV on had none in force: flash missed the end of it.
//
// **Ride-through** (FR-PW6) is the time absent of one outage: to the shutdown, or to the return without
// one. At `observe` the UPS keeps its load, so that ends with the return. An outage whose start wasn't seen,
// or with an unknown spell in it, isn't recorded: a short figure would look like an aging battery.
//
// **Flash.** One record: the count, the latest ride-through and whether a shutdown is in force. A change
// of the last is written on the next tick, after the relays have gone out; the rest at most every
// kCommitIntervalS. A failed write is tried again from kRetryMinS, doubling up to that. A record that flash
// can't read isn't overwritten: the history reads unknown until it's read, no shutdown is taken from it,
// and what's counted meanwhile is added. A corrupt one starts from 0.
//
// **The LM75 and the INA226** are reported only (FR-PW7). The board library can't say that a read failed, so
// a value outside the part's range, 0 V included, reads unknown, and so does one older than kBoardStaleMs.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "storage/nvs_store.h"

namespace aqualink::power {

enum class RideEnd : uint8_t { None, Restored, Shutdown };  // stored: append, never reorder
const char* wire(RideEnd e);  // "" for None, which is null on the wire

struct View {
  int8_t  mains               = -1;  // 1, 0, or -1 unknown
  int32_t mains_absent_s      = -1;  // -1: present or unknown
  int8_t  mains_loss_shutdown = -1;  // 1, 0, or -1 unknown
  int32_t last_ride_through_s = -1;
  RideEnd last_ride_through_end = RideEnd::None;
  int32_t ride_throughs       = -1;
  float   enclosure_f         = NAN;
  float   vin_v               = NAN;
};

struct Inputs {
  uint32_t t_ms = 0;
  int8_t   di3  = -1;  // debounced DI 3. 1 present, 0 absent, -1 invalid
  bool     may_write = true;  // false while a flash write could hold up the valve (FR-UV9)
};

// The LM75 and the INA226, as the io task read them. NaN: no reading.
struct Board {
  float enclosure_c = NAN;
  float vin_v       = NAN;
};

inline constexpr uint32_t kRestoreMs       = 10000;
inline constexpr uint32_t kBoardReadMs     = 10000;  // how often the io task reads the two
inline constexpr uint32_t kBoardStaleMs    = 35000;
inline constexpr uint32_t kCommitIntervalS = 60;
inline constexpr uint32_t kRetryMinS       = 5;

class Monitor {
 public:
  static constexpr const char* kKey = "power";
  static constexpr size_t      kLen = 18;

  Monitor(const config::Config& cfg, storage::Backend& backend, alerts::AlertSink& alerts)
      : cfg_(cfg), be_(backend), alerts_(alerts) {}

  // `uv_held`: a warm reset left UV on, so no shutdown was in force.
  void begin(clock::Now now, bool uv_held = false);
  void board(const Board& b, uint32_t t_ms);
  void tick(const Inputs& in, clock::Now now);
  // Without `may_write` what's unsaved waits for flush(), or for the next tick.
  void stop(clock::Now now, bool may_write = true);
  // Writes at once, unless the relays are still to act on a decision or `may_write` is false. Then the next
  // tick that may does it, and this returns true. If `mains` goes `off` before that tick, the write waits for
  // flush(), and a power cut first would bring the old history back.
  bool forget(clock::Now now, bool may_write = true);
  bool flush(clock::Now now);
  View view() const { return view_; }

  // FR-PW4: in force. Only ever true with `mains` at `on`.
  bool shutdown() const { return shutdown_; }

 private:
  enum class Told : uint8_t { Nothing, Would, Did };  // what `mains_loss_shutdown` says

  bool acts() const {
    return cfg_.feature(config::Feature::Mains) == config::FeatureMode::On;
  }
  void setShutdown(bool on);
  void startOutage(bool seen);
  void endOutage(clock::Now now);
  void record(RideEnd end);
  void tell(Told what, clock::Now now);
  void publish(int8_t di3, uint32_t t_ms);
  bool load(bool* shutdown);
  bool commit(clock::Now now);
  void saved();

  const config::Config& cfg_;
  storage::Backend&     be_;
  alerts::AlertSink&    alerts_;
  View                  view_{};

  // The outage.
  bool     timing_     = false;  // last_ms_ and prev_ are a tick's
  uint32_t last_ms_    = 0;
  int8_t   prev_       = -1;     // DI 3 at the last tick
  bool     out_        = false;
  bool     clean_      = false;  // its start was seen, and no part of it was unknown
  bool     recorded_   = false;  // its ride-through is in the history
  uint64_t absent_ms_  = 0;
  uint32_t present_ms_ = 0;      // of the return in progress
  bool     shutdown_   = false;
  bool     gen_told_   = false;
  Told     told_       = Told::Nothing;

  // The history.
  uint32_t count_  = 0;
  uint32_t last_s_ = 0;
  RideEnd  last_   = RideEnd::None;
  bool     unread_ = false;  // flash has a record that it couldn't read
  bool     dirty_  = false;
  bool     urgent_ = false;  // the shutdown's state changed
  bool     tried_  = false;
  uint32_t last_commit_s_ = 0;
  bool     failed_ = false;  // the last write, or the read before it
  uint32_t wait_s_ = kCommitIntervalS;

  Board    board_{};
  bool     have_board_ = false;
  uint32_t board_ms_   = 0;
};

// Line `i` of `mains show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::power

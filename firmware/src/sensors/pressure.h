// SPDX-License-Identifier: MIT
//
// Pressure scaling, ratiometric correction, filtering, auto-zero and the low-pressure alerts
// (FR-P2 to FR-P9, FR-C3). Task FW-09. FW-12 connects it to the bus, MQTT and the panel.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// - **Calls**, all from the logic task under its mutex: begin() once at boot; then for each
//   frame FrontEnd::sample() and Pipeline::sample(), and each tick FrontEnd::tick() and
//   Pipeline::tick(). Run it only while the `pressure` feature measures (logic/features.h),
//   and call stop() at the change to `off`.
// - **Conversion** (FR-P2, FR-P3). Each output is divided by the rail reading of the same
//   frame. A calibration point's `volts` is the output scaled to a 5.000 V supply
//   (Channel::norm_v), so a point doesn't depend on the rail that day. Two points or more are
//   joined by straight lines and the end lines carry on outside them; one point shifts the
//   nominal line; none is the nominal line, with `calibrated` false.
// - **Sensor faults** (FR-P4). A reading outside 5-95 % of the rail is held out at once and
//   the last good value kept, so a failing wire can't look like low pressure. It's a fault
//   after kFaultMs. A rail or Modbus fault marks both channels invalid without a sensor alert
//   for each: FrontEnd raises the one alert for its cause.
// - **Statistics** (FR-P5, FR-P6) cover p_window_s in kBuckets steps, from fresh samples only.
// - **Stable** (FR-P7): neither channel has spanned more than kStableBandPsi for
//   p_autozero_dwell_s. The PRD gives no band; 0.5 psi is 4x BN-06's noise, and a draw of
//   about 0.2 gpm moves the 20 gal tank further than that in 60 s.
// - **Auto-zero** (FR-P7). One event per quiet period, from the mean ΔP over it, so a still
//   night doesn't fill the median by itself. The pump must be known to be off. Not recorded:
//   a mean past kMaxOffsetPsi, which no pair of ±2 % transducers explains (a housing isolated
//   for a filter change), or a system below lp_alarm_psi. A calibration change clears the
//   history, because old offsets belong to the old one.
// - **Low pressure** (FR-P9). A level must hold for kLevelMs and ends kHystPsi above its
//   threshold. Leaving `alarm` doesn't clear the alert: the registry keeps it listed until
//   it's acknowledged, which is FR-P9's latch. While P1 is invalid the level is unknown, and
//   alerts stay as they were.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/analog.h"
#include "storage/nvs_store.h"

namespace aqualink::pressure {

inline constexpr size_t   kBuckets       = 20;
inline constexpr float    kRatioLow      = 0.05f;  // FR-P4
inline constexpr float    kRatioHigh     = 0.95f;
inline constexpr float    kStableBandPsi = 0.5f;
inline constexpr float    kMaxOffsetPsi  = 5.0f;
inline constexpr float    kCutoffPsi     = 10.0f;  // FR-P9: the 9013FSG2M4 trips below this
inline constexpr float    kHystPsi       = 1.0f;
inline constexpr uint32_t kLevelMs       = 1000;
inline constexpr size_t   kMaxZeros      = 100;    // p_autozero_n's maximum

enum class Fault : uint8_t { None, OpenOrShortLow, ShortHigh, Rail, Modbus };
const char* wire(Fault f);  // contract §3.5; "" for None, which is null on the wire

enum class Low : uint8_t { Unknown, Ok, Warning, Alarm, Tripped };
const char* wire(Low l);  // contract §3.7; "" for Unknown, which is null on the wire

// psi for an output scaled to a 5.000 V supply.
float convert(const config::ChannelCal& cal, float norm_v);

enum class Pump : uint8_t { Unknown, Off, On };

// From other modules, each logic tick.
struct Inputs {
  Pump  pump          = Pump::Unknown;  // DI 4 until `pump` is `on` (FR-P9)
  bool  droplet_fresh = false;          // FR-FL5; false with `droplet` off
  float flow_gpm      = 0;              // derived flow (FR-FL3). NaN reads as not fresh
};

struct Channel {
  bool  valid;
  Fault fault;       // None with valid false: no reading yet
  bool  calibrated;
  float psi;         // the rest are meaningful only while valid
  float mean, min, max;
  float slope;       // psi/s. NaN until half the window has been seen
  float norm_v;      // what to enter in `cal` for this reading
};

struct View {
  Channel  p[config::kCalChannels];
  bool     dp_valid;
  float    dp, dp_mean;   // offset applied
  bool     have_offset;   // false: dp is uncorrected
  float    dp_offset;
  uint16_t offsets;       // events in the median
  uint32_t zero_events;   // auto-zeros since boot
  bool     rail_valid;
  float    rail_v;
  bool     stable;
  Low      low;
  bool     draw;          // a draw is in progress (FR-P8)
};

class Pipeline {
 public:
  static constexpr const char* kKey             = "autozero";
  static constexpr uint32_t    kCommitIntervalS = 3600;  // flash wear, as for the lamp record

  Pipeline(const config::Config& cfg, storage::Backend& be, alerts::AlertSink& alerts,
           const analog::FrontEnd& fe)
      : cfg_(cfg), be_(be), alerts_(alerts), fe_(fe) {}

  // After the config is loaded. Reads the auto-zero history.
  void begin(clock::Now now);
  void sample(const analog::Frame& f);
  void tick(const Inputs& in, clock::Now now);
  // Resolves its alerts and forgets readings and timers. The auto-zero history stays.
  void stop(clock::Now now);

  // FR-C9 clears the history. Persists at once; returns the write's result.
  bool forget(clock::Now now);
  // Before a planned restart. True if nothing was pending or the write succeeded.
  bool flush(clock::Now now);

  View     view() const;
  uint32_t commits() const { return commits_; }

 private:
  struct Series {
    float    t, sum, min, max;
    uint16_t n;
  };
  struct Stats {
    bool  any;
    float mean, min, max, slope;
  };
  // Rolling statistics in fixed memory. Series 0 and 1 are the channels, 2 is raw ΔP.
  class Window {
   public:
    void  setWidth(uint32_t window_ms);  // a change clears it
    void  add(size_t series, uint64_t t, float v);
    void  clear(size_t series);
    Stats stats(size_t series, uint64_t t) const;

   private:
    struct Bucket {
      uint64_t slot;
      Series   s[3];
    };
    Bucket   b_[kBuckets] = {};
    uint32_t step_ms_     = 0;
    bool     has_[3]      = {};
    uint64_t since_[3]    = {};
  };
  struct Ch {
    bool     have = false;       // psi holds a good reading
    bool     suspect = false;    // the latest reading was held out
    uint64_t bad_since = 0;
    Fault    fault = Fault::None;
    bool     recovering = false;
    uint64_t good_since = 0;
    float    ratio = 0, norm_v = 0, psi = 0;
    bool     alerted = false;
  };

  void     syncConfig();
  bool     accept(Ch& c, float ratio, uint64_t t);
  void     drop(size_t ch);
  bool     usable(size_t ch) const;
  void     trackStable(uint64_t t, bool fresh);
  void     trackLevel(uint64_t t);
  void     tickZero(const Inputs& in, clock::Now now);
  void     tickTrip(const Inputs& in);
  void     tickAlerts(clock::Now now);
  float    offset() const;
  bool     commit(clock::Now now);
  uint32_t calPrint() const;

  const config::Config&   cfg_;
  storage::Backend&       be_;
  alerts::AlertSink&      alerts_;
  const analog::FrontEnd& fe_;

  Window   win_;
  Ch       ch_[config::kCalChannels];
  uint64_t t_ = 0;  // the latest frame

  // Pressures within the band since `stable_since_`.
  bool     steady_ = false;
  uint64_t stable_since_ = 0;
  float    lo_[config::kCalChannels] = {}, hi_[config::kCalChannels] = {};
  // Steady and no draw since `zero_since_`.
  bool     zero_run_ = false, zero_used_ = false, quiet_ = false, draw_ = false;
  uint64_t zero_since_ = 0;
  double   zero_sum_ = 0;
  uint32_t zero_n_ = 0;
  bool     droplet_idle_ = false;
  uint64_t droplet_idle_since_ = 0;

  // Auto-zero history in milli-psi, oldest first.
  int16_t  zeros_[kMaxZeros] = {};
  size_t   n_zeros_ = 0;
  uint32_t zero_events_ = 0;
  uint32_t cal_print_ = 0, cfg_rev_ = 0;
  bool     dirty_ = false, urgent_ = false;
  uint32_t last_commit_s_ = 0, commits_ = 0;

  Low      level_ = Low::Ok, want_ = Low::Ok, alerted_ = Low::Ok;
  uint64_t want_since_ = 0;
  bool     below_cut_ = false, tripped_ = false, trip_alerted_ = false;
  uint64_t cut_since_ = 0;
};

// FR-P8, for the comms task's copy of the view: 1 Hz during a draw, otherwise when P1, P2 or
// ΔP has moved p_deadband_psi, and every 60 s. A change of validity, fault, `stable` or offset
// goes at once, within the contract's 2 per second (§1.4).
class PublishGate {
 public:
  bool due(const View& v, float deadband_psi, uint32_t now_ms, bool force) const;
  void sent(const View& v, uint32_t now_ms);

 private:
  bool     have_    = false;
  View     last_    = {};
  uint32_t last_ms_ = 0;
};

}  // namespace aqualink::pressure

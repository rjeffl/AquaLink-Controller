// SPDX-License-Identifier: MIT
//
// Pump current, cycle detection and start-transient capture (FR-WP1 to FR-WP11; contract §3.4).
//
// Task FW-14, in FW-33's slot. The start, control-box, short-cycle and plausibility rules are in
// logic/diagnostics.
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock or switches the
// pump (FR-WP10).
//
// logic/controller calls it, from the logic task under its mutex: begin() once at boot, and while the
// `pump` feature measures, sample() for each Waveshare frame after analog::FrontEnd has it, and
// tick() each logic tick, before sensors/pressure. stop() at the change to `off`, forget() for the
// bench data reset (FR-C9), flush() before a planned restart.
//
// **What others read. FROZEN by FW-33**: logic/leaks (FW-16) and the controller are built to it.
// - **Whether the pump runs is Controller's to say, not this view's**: `Snapshot::pump_on`, or
//   `leaks::Inputs::pump_on`. It's DI 4 until the `pump` feature is `on` and `source` is Ct, and then
//   `running` (FR-WP2). 1, 0, or -1 unknown: "off" is `== 0`, never `!pump_on`.
// - `source` turns Ct with the first good AI4 reading, and stays while the CT is invalid, so that a dead
//   CT reads as unknown and not as DI 4.
// - `running` is -1 whenever `ct_valid` isn't 1 (FR-WP11), the rail and Modbus faults included.
// - `current_a` is NaN whenever `ct_valid` isn't 1.
// - A negative count or a NaN is unknown, and null on the wire.
//
// **Until `pump_on_a` and `pump_off_a` are set** (they have no default), `current_a`, `ct_valid` and
// `source` work, so the thresholds can be chosen from the reading. `running` is unknown, never "off",
// and so are the counts, the totals and `Snapshot::pump_on` at `on`. No rule runs.
//
// - **On/off** (FR-WP2). At or above `pump_on_a` for kOnMs is on; below `pump_off_a` for kOffMs is
//   off. Each is timed from its first sample, so the debounce doesn't change a duration. A pump
//   found running, at boot or after a gap, is on, but isn't a start, a cycle or a surge.
// - **Any gap** (a Modbus or rail fault, a CT fault) makes the state unknown and drops the cycle it
//   falls in. Its start and the time up to the gap stay counted. Alerts stay as they were.
// - **CT** (FR-WP11). Valid from the first reading until P1 rises without current. A dead CT and a
//   stopped pump read the same, so a restart forgets the fault until P1 next rises. Current at or
//   above `pump_on_a` for kOnMs ends it.
// - **Gain** (FR-WP1) is Config::ctGain(). A change drops the cycle in progress, the latest start and the
//   latest cycle, and rescales the learned currents, which are the same volts read another way. The
//   record keeps the gain its currents are in. After a new CT, reset both baselines instead.
//   `pump_on_a` and `pump_off_a` stay as they are, in amps.
// - **Surge end** is `surge_end_ratio` x the learned steady current. While that's being learned
//   it's x this start's own current over kSettleMs after the window.
// - **Baselines** are means over the first kLearnN healthy cycles: a clean start, no alert during the
//   run, nothing clipped after the start window and kMinSteadyN steady samples. The start's and the
//   current's are learned and reset separately; `cycles_learned` is the lower count. Slow start, low
//   current and overload aren't judged before then.
// - **Steady current** leaves out the start window and the last kTailMs, where the CT is falling.
// - **Rolling figures** start again at a boot. `cycles_per_h` reads unknown until kHourSeenMs of the last
//   hour have been seen, and `duty_pct`, a share of the time seen in the last 24 h, until an hour
//   has. `mean_cycle_s` covers complete cycles in the last 24 h.
// - **`cycles_today`** turns over at local midnight (local_day()) and is unknown while the wall clock
//   is. A clock set back by a day or less, past midnight, doesn't turn it over again. Starts
//   counted before the clock is known are added if all of them were today.
// - **Flash.** One record, written at most every kCommitIntervalS, and at once when a baseline is
//   complete or reset. A failed write waits for the next. A record that flash can't read isn't
//   overwritten: totals read unknown, and what's counted meanwhile is added once it's read. A
//   corrupt one starts from 0.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/diagnostics.h"
#include "sensors/analog.h"
#include "storage/nvs_store.h"

namespace aqualink::pump {

enum class Source : uint8_t { Di4, Ct };
const char* wire(Source s);  // "di4" | "ct"

// FR-WP3, the latest start.
struct Start {
  bool    have            = false;
  float   surge_peak_a    = NAN;
  bool    surge_peak_clipped = false;
  int32_t surge_ms        = -1;
  int32_t surges          = -1;
};
// FR-WP5, the latest complete cycle.
struct Cycle {
  bool    have         = false;
  int64_t start_unix_s = 0;  // 0: wall clock unknown
  int32_t run_s        = -1;
  float   steady_a = NAN, steady_dev_a = NAN, steady_max_a = NAN;
  float   p1_start_psi = NAN, p1_end_psi = NAN, rise_psi_s = NAN;
};
// FR-WP3, FR-WP4. Each figure is NaN or -1 while learning.
struct Baseline {
  float   surge_peak_a = NAN;
  int32_t surge_ms     = -1;
  float   steady_a = NAN, steady_dev_a = NAN;
  int32_t cycles_learned = -1;
};

struct View {
  Source   source    = Source::Di4;
  int8_t   running   = -1;   // from the CT. 1, 0, or -1 unknown
  int8_t   ct_valid  = -1;   // FR-WP11. 1, 0, or -1 unknown
  float    current_a = NAN;
  int32_t  cycles_today = -1;
  float    cycles_per_h = NAN;
  double   run_h_total  = NAN;
  int32_t  starts_total = -1;
  int32_t  mean_cycle_s = -1;
  float    duty_pct     = NAN;
  Start    last_start{};
  Cycle    last_cycle{};
  Baseline baseline{};
};

struct Inputs {
  uint32_t t_ms   = 0;
  int8_t   di4    = -1;   // the Hawkeye, for the cross-check. 1, 0, or -1 unknown
  float    p1_psi = NAN;  // NaN while P1 isn't valid or `pressure` is off
  bool     pressure = false;  // `pressure` measures. The registry drops `ct_fault` while it doesn't
};

inline constexpr uint8_t  kAiCt       = 3;       // AI4, 0-based
inline constexpr float    kClipA      = 19.6f;   // 98 % of the CT's 20 A range
inline constexpr uint16_t kClipMv     = 9900;    // and of the Waveshare's 10 V
inline constexpr uint32_t kOnMs       = 200;
inline constexpr uint32_t kOffMs      = 1000;    // a contactor bounce or a repeated surge isn't a stop
inline constexpr uint32_t kStartGapMs = 200;     // a longer gap in the start window spoils the capture
inline constexpr uint32_t kSettleMs   = 1000;
inline constexpr uint32_t kSettleMinN = 10;
inline constexpr uint32_t kTailMs     = 500;
inline constexpr uint32_t kMinSteadyN = 125;     // 5 s
inline constexpr uint8_t  kLearnN     = 10;
inline constexpr uint32_t kOverHoldMs = 2000;    // FR-WP9 "sustained"
inline constexpr uint32_t kDryHoldMs  = 5000;
inline constexpr uint32_t kHourSeenMs = 50 * 60 * 1000;
inline constexpr uint32_t kDaySeenMs  = 60 * 60 * 1000;

// Days since 1970 in local time, and the seconds since local midnight. US Eastern, with the US
// daylight-saving rule: the rest of the firmware knows only UTC.
int32_t local_day(int64_t unix_s, uint32_t* since_midnight_s);

class Monitor {
 public:
  static constexpr const char* kKey             = "pump";
  static constexpr uint32_t    kCommitIntervalS = 3600;  // flash wear, as for the lamp record
  static constexpr uint32_t    kReadRetryS      = 60;

  Monitor(const config::Config& cfg, storage::Backend& be, alerts::AlertSink& alerts,
          const analog::FrontEnd& fe)
      : cfg_(cfg), be_(be), alerts_(alerts), fe_(fe) {}

  void begin(clock::Now now);
  void sample(const analog::Frame& f);
  void tick(const Inputs& in, clock::Now now);
  // The feature went off: resolve its alerts and forget readings. Totals and baselines stay.
  void stop(clock::Now now);
  bool forget(clock::Now now);  // FR-C9. The write's result
  bool flush(clock::Now now);   // true if nothing was pending or the write succeeded
  // `reset_baseline` (contract §4.4): learn it again. Persisted at once; the write's result.
  bool resetStart(clock::Now now);
  bool resetCurrent(clock::Now now);
  View     view() const { return view_; }
  uint32_t commits() const { return commits_; }
  // The latest start's samples (FR-C4), or 0 if they weren't whole or a newer start has begun. They
  // last until the next one, and only under the logic task's mutex.
  size_t   startProfile(const diagnostics::Sample** s) const {
    *s = cap_;
    return profile_ ? cap_n_ : 0;
  }

 private:
  enum class State : uint8_t { Unknown, Off, On };

  // Sums over a rolling window of N slots, the current one included.
  struct Slot {
    uint32_t id;  // 0: empty
    uint32_t run_ms, seen_ms, cycle_ms;
    uint16_t starts, cycles;
  };
  template <size_t N, uint32_t WidthMs>
  struct Rolling {
    Slot  s[N] = {};
    void  clear() {  // in place: too large for a temporary on a task's stack
      for (Slot& x : s) x.id = 0;
    }
    Slot& at(uint64_t t) {
      const uint32_t id = static_cast<uint32_t>(t / WidthMs) + 1;
      Slot&          x  = s[id % N];
      if (x.id != id) x = Slot{id, 0, 0, 0, 0, 0};
      return x;
    }
    Slot sum(uint64_t t) const {
      const uint32_t id = static_cast<uint32_t>(t / WidthMs) + 1;
      Slot           o{};
      for (const Slot& x : s) {
        if (x.id == 0 || x.id + N <= id) continue;
        o.run_ms += x.run_ms;
        o.seen_ms += x.seen_ms;
        o.cycle_ms += x.cycle_ms;
        o.starts = static_cast<uint16_t>(o.starts + x.starts);
        o.cycles = static_cast<uint16_t>(o.cycles + x.cycles);
      }
      return o;
    }
  };

  // The run in progress.
  struct Run {
    uint64_t start  = 0;
    uint32_t win_ms = 0;
    bool     partial = false;   // found running: no start, surge or cycle
    float    p1_start = NAN;
    // Start window. The samples are in cap_.
    bool     gap = false, judged = false, clean = false;
    float    peak = 0, ref = NAN;
    float    settle_sum = 0;
    uint32_t settle_n = 0;
    // Steady current (Welford), fed through tail_.
    uint32_t n = 0;
    double   mean = 0, m2 = 0;
    float    max = 0;
    bool     clipped = false, alerted = false;
  };
  struct Tail {
    uint64_t t;
    float    a;
  };

  void  syncGain();
  float clipA() const { return std::fmin(kClipA, kClipMv / 1000.0f / gain_); }
  bool  commissioned() const;
  bool  startLearned() const { return n_start_ >= kLearnN; }
  bool  currentLearned() const { return n_current_ >= kLearnN; }
  float baseSteady() const { return static_cast<float>(sum_steady_ / kLearnN); }

  void  lost();         // the current is unknown from here
  void  beginRun(uint64_t t, bool partial);
  void  confirmStart(uint64_t t);
  void  runSample(uint64_t t, uint32_t dt, float a);
  void  capture(uint64_t t, uint32_t dt, float a);
  void  steady(uint64_t t, float a);
  void  addSteady(float a);
  void  judgeStart();
  void  endRun(uint64_t t);
  void  clearRunFlags();
  void  learn();
  void  addRun(uint64_t t, uint64_t ms);
  void  tickDay(clock::Now now);
  void  tickCt(const Inputs& in, uint64_t t, clock::Now now);
  void  tickAlerts(uint64_t t, clock::Now now);
  void  crossCheck(int8_t di4, uint64_t t);
  void  buildView(uint64_t t, clock::Now now);
  void  dropStart();
  void  dropCurrent();
  bool  load();
  bool  commit(clock::Now now);

  const config::Config&   cfg_;
  storage::Backend&       be_;
  alerts::AlertSink&      alerts_;
  const analog::FrontEnd& fe_;
  View                    view_{};

  // The CT.
  Source   source_ = Source::Di4;
  float    amps_   = NAN;
  float    gain_   = config::kCtGainDefault;  // of every current held here, the sums included
  bool     ct_bad_ = false;
  bool     have_last_ = false;
  uint64_t last_t_ = 0;
  State    state_ = State::Unknown;
  bool     pend_hi_ = false, pend_lo_ = false;
  uint64_t hi_since_ = 0, lo_since_ = 0;
  uint64_t held_ms_ = 0;  // time since lo_since_, which counts only if the pump didn't stop

  Run                 run_{};
  static constexpr size_t kCapN = 160;  // 5 s at 25 Hz, and room
  diagnostics::Sample cap_[kCapN] = {};
  size_t              cap_n_      = 0;
  bool                profile_    = false;  // cap_ is all of view_.last_start
  static constexpr size_t kTailN = 16;
  Tail                tail_[kTailN] = {};
  size_t              tail_n_ = 0;

  // Conditions, which outlast a gap.
  diagnostics::Hold           over_{}, low_{};
  bool                        long_ = false;
  diagnostics::CtPlausibility plaus_{};
  bool                        verdict_new_ = false;
  diagnostics::StartFault     verdict_ = diagnostics::StartFault::None;
  bool start_alert_ = false, short_alert_ = false, dry_alert_ = false, over_alert_ = false,
       ct_alert_ = false, pressure_ = false;
  bool     differs_ = false, differ_logged_ = false;
  uint64_t differs_since_ = 0;

  Rolling<60, 60000>   hour_{};
  Rolling<48, 1800000> day_{};
  float    p1_ = NAN;             // as the last tick had it
  bool     have_wall_ = false;
  int64_t  wall_ms_   = 0;        // unix milliseconds at time 0 of FrontEnd's clock
  uint32_t new_starts_ = 0;       // since the last tick
  uint32_t undated_ = 0, undated_since_ = 0;  // counted with no wall clock, from this mono_s

  // Persisted.
  uint64_t run_ms_total_ = 0;
  uint32_t starts_total_ = 0;
  int32_t  today_day_    = 0;     // local_day(), 0 unknown
  uint32_t today_        = 0;
  uint8_t  n_start_ = 0, n_current_ = 0;
  float    sum_peak_ = 0, sum_ms_ = 0, sum_steady_ = 0, sum_dev_ = 0;
  diagnostics::Trend trend_{};

  bool     unread_ = false;       // flash has a record that couldn't be read
  bool     drop_start_ = false, drop_current_ = false;  // reset since: don't take the record's
  bool     dirty_ = false, urgent_ = false;
  uint32_t last_commit_s_ = 0, last_read_s_ = 0, commits_ = 0;
};

// Line `i` of `pump show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::pump

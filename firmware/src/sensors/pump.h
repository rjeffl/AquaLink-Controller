// SPDX-License-Identifier: MIT
//
// Pump current, cycle detection and start-transient capture (FR-WP1 to FR-WP11; contract §3.4).
//
// SLOT from FW-33, built by FW-14: it measures nothing yet, so every field reads unknown. The pump
// rules go in logic/diagnostics.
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
// - A negative count or a NaN is unknown, and null on the wire. Totals start at 0 once FW-14 counts them.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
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
};

class Monitor {
 public:
  Monitor(const config::Config&, storage::Backend&, alerts::AlertSink&, const analog::FrontEnd&) {}

  void begin(clock::Now now);
  void sample(const analog::Frame& f);
  void tick(const Inputs& in, clock::Now now);
  // The feature went off: resolve its alerts and forget readings. Totals and baselines stay.
  void stop(clock::Now now);
  bool forget(clock::Now now);  // FR-C9. The write's result
  bool flush(clock::Now now);   // true if nothing was pending or the write succeeded
  View view() const { return view_; }

 private:
  View view_{};
};

// Line `i` of `pump show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::pump

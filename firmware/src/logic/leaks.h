// SPDX-License-Identifier: MIT
//
// Unmetered draw, hydrant toggle, passive decay and the away decay test (FR-D1 to FR-D5; contract
// §3.7).
//
// SLOT from FW-33, built by FW-16: it decides nothing yet, so every field reads unknown.
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// logic/controller calls it, from the logic task under its mutex, while `droplet` or `pressure`
// measures: tick() each logic tick, last of the feature modules, so its inputs are this tick's. stop()
// when both are off, forget() for the bench data reset (FR-C9), flush() before a planned restart.
//
// **Inputs, frozen by FW-33.** Each is unknown while its feature is off or its source has failed.
// Unknown must never count as "no flow", "pump off" or "steady pressure":
// - **Flow**: `droplet.fresh == 1`, then `droplet.flow_gpm`, exactly 0 below the deadband
//   (comms/droplet.h). Not fresh: `unmetered_draw` is unknown, not true and not false (FR-D1).
// - **Pump**: `pump_on` 1, 0 or -1. It's already the right source, DI 4 or the CT (sensors/pump.h).
// - **Pressure**: `pressure.p[0].valid`, then `psi` and `slope`. `slope` is NaN until half of
//   `p_window_s` has been seen after a gap. A rail, Modbus or sensor fault clears `valid` at once or
//   within a second, and the view doesn't say how old a reading is: `valid` is the freshness test.
//   With `pressure` off, `valid` is false.
// - **Valve**: `valve_powered` is Relay 1 on with 12 V seen: it has no position feedback (contract §3.3).
// Home and away stay in the comms task today (comms/away.h). FW-16 has to bring them here.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "comms/droplet.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/pressure.h"
#include "storage/nvs_store.h"

namespace aqualink::leaks {

// FR-D5, the latest away test.
struct AwayTest {
  bool    have             = false;
  int64_t start_unix_s     = 0;  // 0: wall clock unknown
  int32_t dur_s            = -1;
  float   drop_psi         = NAN;
  float   rate_psi_min     = NAN;
  float   baseline_psi_min = NAN;  // NaN: none yet
  int8_t  exceeded         = -1;   // 1, 0, or -1 without a baseline
};

struct View {
  int8_t   unmetered_draw    = -1;  // 1, 0, or -1 unknown
  int32_t  unmetered_draw_s  = -1;
  int8_t   hydrant           = -1;  // 1, 0, or -1 unknown
  int32_t  hydrant_expires_s = -1;
  float    decay_psi_min     = NAN;
  AwayTest away{};
};

struct Inputs {
  uint32_t       t_ms = 0;
  droplet::View  droplet{};
  int8_t         pump_on = -1;
  pressure::View pressure{};
  bool           valve_powered = false;
};

class Monitor {
 public:
  Monitor(const config::Config&, storage::Backend&, alerts::AlertSink&) {}

  void begin(clock::Now now);
  void tick(const Inputs& in, clock::Now now);
  void stop(clock::Now now);
  bool forget(clock::Now now);
  bool flush(clock::Now now);
  View view() const { return view_; }

 private:
  View view_{};
};

// Line `i` of `leaks show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::leaks

// SPDX-License-Identifier: MIT
//
// Droplet: derived flow, deadband, freshness and the per-interval ΔP (FR-FL1 to FR-FL5, FR-FC1,
// FR-FC2; contract §3.5 `interval`, §3.7 `droplet`).
//
// SLOT from FW-33, built by FW-13: it measures nothing yet, so every field reads unknown.
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// logic/controller calls it, from the logic task under its mutex, only while the `droplet` feature
// measures: tick() each logic tick, before sensors/pump and sensors/pressure, and stop() at the
// change to `off`. FW-13 adds the subscription in app/tasks.cpp and the way in for a message.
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

struct Inputs {
  uint32_t t_ms   = 0;
  float    dp_psi = NAN;     // offset applied; NaN while ΔP isn't valid or `pressure` is off
  bool     stable = false;   // FR-P7's. Rarely true during a draw: FR-FC2 needs its own rule (FW-09)
};

class Monitor {
 public:
  explicit Monitor(const config::Config&) {}

  void tick(const Inputs& in, clock::Now now);
  void stop(clock::Now now);  // the feature went off: forget everything
  View view() const { return view_; }

 private:
  View view_{};
};

// Line `i` of `droplet show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::droplet

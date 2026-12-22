// SPDX-License-Identifier: MIT
//
// Simulated plant for simulation mode (FR-DX1). Task FW-06.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). In the `stamplc_sim` build the `io` task
// takes its raw input byte from here instead of the expander, and still runs it through
// the debouncer, so the whole input path is exercised on a bare board. The relays stay
// off in that build whatever logic asks for; the plant sees logic's outputs instead.
//
// The model, from the interlock tests: a Viqua that's ready `warm_s` after power-on if its
// lamp is good, its NC contact (DI 2) on the valve branch, the valve's 12 V sense (DI 1),
// the branch fuse (DI 5), mains sense (DI 3) and the Hawkeye pump switch (DI 4).

#pragma once

#include <cstdint>

#include "logic/interlock.h"

namespace aqualink::sim {

// Bit n is IN(n+1), 1 = energized (controller::kDi* positions).
struct Plant {
  // Knobs, set from the console.
  bool     lamp_ok       = true;   // false: the Viqua never reports ready (scripted UV fault)
  uint32_t warm_s        = 60;     // Viqua warm-up
  bool     nc_open       = false;  // NC wire broken: DI 2 reads ready always (FR-UV8)
  bool     fuse_ok       = true;   // valve branch fuse (FR-V8)
  bool     contact_stuck = false;  // Viqua NO contact stuck: 12 V past an unlit lamp (FR-UV9)
  bool     valve_wire_ok = true;   // Relay 1 to the valve (FR-V7)
  bool     mains         = true;   // DI 3
  bool     pump          = false;  // DI 4

  // Raw input byte for this instant, given logic's latest outputs.
  uint8_t inputs(const interlock::Outputs& o, uint32_t mono_s);

 private:
  bool     uv_was_on_ = false;
  uint32_t uv_on_at_  = 0;
};

}  // namespace aqualink::sim

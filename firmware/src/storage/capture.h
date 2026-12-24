// SPDX-License-Identifier: MIT
//
// High-rate capture to the flash `storage` partition (FR-DX3).
//
// SLOT from FW-33, built by FW-17: it records nothing yet.
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// logic/controller calls it, from the logic task under its mutex: sample() for each Waveshare frame while
// `pressure`, `pump` or `temperature` measures, tick() each logic tick, stop() when all three are off,
// and forget() for the bench data reset (FR-C9). It has no topic or entity. Flash writes belong to the
// `store` task (PRD §7.2), so FW-17 hands frames over; it must not write from here.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "sensors/analog.h"

namespace aqualink::capture {

struct View {
  bool     running = false;
  uint32_t frames  = 0;
};

class Recorder {
 public:
  void sample(const analog::Frame& f);
  void tick(uint32_t t_ms, clock::Now now);
  void stop(clock::Now now);
  bool forget(clock::Now now);
  View view() const { return view_; }

 private:
  View view_{};
};

// Line `i` of `capture show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::capture

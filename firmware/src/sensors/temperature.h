// SPDX-License-Identifier: MIT
//
// Water and pipe-air temperatures: thermistor conversion and probe validity (FR-T1 to FR-T4; contract
// §3.6a).
//
// SLOT from FW-33, built by FW-24: it measures nothing yet, so every field reads unknown.
// ARDUINO-FREE: builds under env:native (FR-DX4). No reading moves the valve or switches UV (§5.11).
//
// logic/controller calls it, from the logic task under its mutex, only while the `temperature`
// feature measures: sample() for each Waveshare frame after analog::FrontEnd has it, tick() each logic
// tick, and stop() at the change to `off`.
//
// `f` is NaN whenever there's no temperature to show: a fault, or no reading yet, when `fault` is None.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/analog.h"

namespace aqualink::temperature {

enum class Probe : uint8_t { Tank, UvChamber, PipeAir, Count };  // AI6, AI7, AI8
inline constexpr size_t kProbes = static_cast<size_t>(Probe::Count);
const char* wire(Probe p);  // "tank" | "uv_chamber" | "pipe_air"

enum class Fault : uint8_t { None, Open, Short, Rail, Modbus };
const char* wire(Fault f);  // "" for None, which is null on the wire

struct Reading {
  float f     = NAN;  // °F
  Fault fault = Fault::None;
};
struct View {
  Reading p[kProbes];
};

class Monitor {
 public:
  Monitor(const config::Config&, alerts::AlertSink&, const analog::FrontEnd&) {}

  void sample(const analog::Frame& f);
  void tick(uint32_t t_ms, clock::Now now);
  void stop(clock::Now now);  // resolve its alerts and forget everything
  View view() const { return view_; }

 private:
  View view_{};
};

// Line `i` of `temperature show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::temperature

// SPDX-License-Identifier: MIT
//
// Mains sense, ride-through timing, enclosure temperature and supply voltage (FR-PW1 to FR-PW7;
// contract §3.6).
//
// SLOT from FW-33, built by FW-15: it measures nothing yet, so every field reads unknown, DI 3 included.
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// **INERT.** Nothing here reaches the interlock. FW-15 adds the mains-loss decision, and its only way
// there is Controller::requestMainsLoss(), which nothing calls today. That's a safety-path change
// with its own review.
//
// logic/controller calls it, from the logic task under its mutex: begin() once at boot, tick() each
// logic tick while the `mains` feature measures, stop() at the change to `off`, forget() for the bench
// data reset (FR-C9), flush() before a planned restart.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "storage/nvs_store.h"

namespace aqualink::power {

enum class RideEnd : uint8_t { None, Restored, Shutdown };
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

// Line `i` of `mains show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::power

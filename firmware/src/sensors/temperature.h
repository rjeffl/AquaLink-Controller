// SPDX-License-Identifier: MIT
//
// Water and pipe-air temperatures: thermistor conversion, probe validity and the three
// temperature alerts (FR-T1 to FR-T4, FR-C7; contract §3.6a, §5.4). Task FW-24.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). No reading moves the valve or switches UV
// (§5.11): nothing here reaches the interlock.
//
// logic/controller calls it, from the logic task under its mutex, only while the `temperature`
// feature measures: sample() for each Waveshare frame after analog::FrontEnd has it, tick() each logic
// tick, and stop() at the change to `off`.
//
// - **Conversion** (FR-T2). Each channel's ratio to the rail of the same frame is averaged over
//   kWindowMs, then R = R2 (1 - x) / x - R1 and the β equation. R1, R2 and an offset are the
//   channel's calibration (config::ProbeCal), nominal until set.
// - **Probe faults.** A ratio below kOpenRatio is an open probe or a lead shorted to ground; a
//   resistance below kShortOhm is a shorted probe (a ratio of about 0.91). A reading like that
//   is never averaged; after analog::kFaultMs it's a fault, and it ends after analog::kRecoverMs
//   of good readings. A rail or Modbus fault is FrontEnd's and marks all three.
// - `f` is NaN whenever there's no temperature to show: a fault, or a window not yet full, when
//   `fault` is None. Never a last value.
// - **Alerts.** A condition must hold kRaiseMs to start and kClearMs to end, and ends kHystF
//   past its threshold. An unknown reading leaves an alert as it is.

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
static_assert(kProbes == config::kProbeCals, "a calibration per probe");
const char* wire(Probe p);  // "tank" | "uv_chamber" | "pipe_air"

enum class Fault : uint8_t { None, Open, Short, Rail, Modbus };
const char* wire(Fault f);  // "" for None, which is null on the wire

inline constexpr uint8_t  kAiFirst   = 5;  // AI6, 0-based
inline constexpr float    kBeta      = 3950.0f;
inline constexpr float    kR25Ohm    = 10000.0f;
inline constexpr float    kOpenRatio = 0.01f;    // about 1 MΩ, far below any water temperature
inline constexpr float    kShortOhm  = 300.0f;   // about 260 °F
inline constexpr uint32_t kWindowMs  = 10000;    // FR-T2: "at least 10 s"
inline constexpr float    kHystF     = 2.0f;
inline constexpr uint32_t kRaiseMs   = 30000;
inline constexpr uint32_t kClearMs   = 60000;

// β equation. NaN for a resistance that isn't positive.
float fahrenheit(float ohm);
float ohmAt(float f);  // its inverse
// The thermistor's resistance from the channel's ratio to the rail.
float resistance(float ratio, float r1, float r2);

struct Reading {
  float f     = NAN;  // °F
  Fault fault = Fault::None;
  // For `temperature show`. NaN while there's no value.
  float ratio   = NAN;  // averaged, or the latest frame's while f is NaN
  float ohm     = NAN;  // the thermistor, from the averaged ratio
  float r2_32f  = NAN;  // the R2 that would read this as 32 °F, for an ice bath (FR-C7)
};
struct View {
  Reading p[kProbes];
};

class Monitor {
 public:
  Monitor(const config::Config& cfg, alerts::AlertSink& alerts, const analog::FrontEnd& fe)
      : cfg_(cfg), alerts_(alerts), fe_(fe) {}

  void sample(const analog::Frame& f);
  void tick(uint32_t t_ms, clock::Now now);
  void stop(clock::Now now);  // resolve its alerts and forget everything
  View view() const { return view_; }

 private:
  static constexpr uint32_t kBucketMs = 500;
  static constexpr size_t   kBuckets  = kWindowMs / kBucketMs + 1;
  struct Bucket {
    uint64_t slot;
    float    sum;
    uint16_t n;
  };
  struct Ch {
    Bucket   b[kBuckets] = {};
    bool     filling = false;  // good readings since `since`
    uint64_t since   = 0;
    float    last    = NAN;    // the latest frame's ratio
    bool     suspect = false, recovering = false;
    uint64_t bad_since = 0, good_since = 0;
    Fault    fault = Fault::None;
  };
  // A level with a hold on each side. `on` only changes on a known reading.
  struct Hold {
    bool     on = false, pending = false;
    uint64_t since = 0;
    bool     update(bool want, uint64_t t);  // true if `on` changed
  };

  void     clear(Ch& c);
  Reading  read(size_t i, uint64_t t) const;
  void     tickFreeze(uint64_t t, clock::Now now);
  void     tickUvHot(uint64_t t, clock::Now now);
  void     tickProbes(clock::Now now);

  const config::Config&   cfg_;
  alerts::AlertSink&      alerts_;
  const analog::FrontEnd& fe_;

  Ch    ch_[kProbes];
  View  view_{};
  Hold  cold_[kProbes];  // tank and pipe air only
  Hold  hot_;
  Fault bad_[kProbes] = {};  // open or short, until a temperature is read again
  char  probe_why_[alerts::kReasonCap] = {};
};

// Line `i` of `temperature show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::temperature

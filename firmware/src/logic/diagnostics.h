// SPDX-License-Identifier: MIT
//
// Pump rules: start transient, control box, short cycle and CT plausibility (FR-WP3, FR-WP4,
// FR-WP7, FR-WP11). Task FW-14. sensors/pump calls them, keeps the baselines and raises the
// alerts. The leak and decay rules are in logic/leaks (FW-16).
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here switches anything (FR-WP10).
//
// Times are milliseconds on analog::FrontEnd's 64-bit clock, which doesn't wrap.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace aqualink::diagnostics {

// A condition with a hold on each side.
struct Hold {
  bool     on = false, pending = false;
  uint64_t since = 0;
  bool     update(bool want, uint64_t t, uint32_t raise_ms, uint32_t clear_ms);  // returns `on`
};

// --- start transient (FR-WP3) ---

struct Sample {
  uint16_t t_ms;     // since the start
  uint16_t centi_a;
};
struct Envelope {
  int32_t surge_ms;  // until current first falls below `end_a`. 0: it was never above
  int32_t surges;    // times it rose to `end_a`
  bool    settled;   // false: still above at the end of the window, where surge_ms stops
};
// A fall takes two samples in a row below `end_a`, and a repeat two in a row at or above it, so one
// noisy sample is neither.
Envelope envelope(const Sample* s, size_t n, uint32_t window_ms, float end_a);

// --- control box (FR-WP4) ---

inline constexpr uint32_t kResolutionMs = 80;  // two samples: a smaller change isn't a change
inline constexpr size_t   kTrendMax     = 20;  // starts kept: `pump_trend_n`'s maximum
inline constexpr size_t   kTrendSteps   = 3;

// The trend rule: over the last `pump_trend_n` starts the surge never got shorter, and grew at kTrendSteps of
// them or more, so one odd start isn't a trend.
class Trend {
 public:
  void     add(uint32_t surge_ms);
  bool     rising(size_t starts) const;  // 2 to kTrendMax. False until that many are held
  void     clear() { n_ = 0; }
  size_t   size() const { return n_; }
  uint16_t at(size_t i) const { return ms_[i]; }  // oldest first

 private:
  uint16_t ms_[kTrendMax] = {};
  size_t   n_           = 0;
};

enum class StartFault : uint8_t { None, NeverSettled, Repeated, Slow, Trend };
// `baseline_ms` is negative while learning, when Slow can't be judged.
StartFault start_fault(const Envelope& e, float baseline_ms, float margin, bool rising);

// --- short cycle (FR-WP7) ---

inline constexpr uint32_t kShortMinCycles = 3;  // complete cycles before their mean is judged

enum class ShortCycle : uint8_t { None, Rate, Duration };
// All three over the last hour. Pump starts imply a draw, so the count stands in for FR-WP7's
// "during sustained draw".
ShortCycle short_cycle(uint32_t starts, uint32_t cycles, uint32_t cycle_ms, uint32_t max_per_h,
                       uint32_t min_s);

// --- CT plausibility (FR-WP11) ---

// Call it while the CT says the pump is off, and reset() otherwise. P1 is smoothed over kSmoothMs,
// so a pressure spike isn't a rise.
class CtPlausibility {
 public:
  static constexpr uint32_t kSmoothMs = 5000;

  // True once P1 is more than `rise_psi` above its lowest within the last `window_s`.
  bool  update(uint64_t t, float p1_psi, float rise_psi, uint32_t window_s);
  void  reset();
  float rise() const { return rise_; }  // at the last update

 private:
  static constexpr size_t kBuckets = 20;
  struct Bucket {
    uint64_t slot;  // 0: empty
    float    low;
  };
  Bucket   b_[kBuckets] = {};
  uint32_t step_ms_     = 0;
  bool     have_        = false;
  uint64_t last_        = 0;
  float    p_ = 0, rise_ = 0;
};

}  // namespace aqualink::diagnostics

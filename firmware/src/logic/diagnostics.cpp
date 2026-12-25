// SPDX-License-Identifier: MIT
//
// Pump rules (FR-WP3, FR-WP4, FR-WP7, FR-WP11). Task FW-14. Arduino-free.

#include "logic/diagnostics.h"

#include <algorithm>

namespace aqualink::diagnostics {

bool Hold::update(bool want, uint64_t t, uint32_t raise_ms, uint32_t clear_ms) {
  if (want == on) {
    pending = false;
    return on;
  }
  if (!pending) since = t;
  pending = true;
  if (t - since >= (on ? clear_ms : raise_ms)) {
    on      = want;
    pending = false;
  }
  return on;
}

Envelope envelope(const Sample* s, size_t n, uint32_t window_ms, float end_a) {
  Envelope e{-1, 0, true};
  bool     above = false;
  size_t   hi = 0, lo = 0;
  uint32_t t_lo = 0;
  for (size_t i = 0; i < n; ++i) {
    if (s[i].centi_a >= end_a * 100.0f) {
      ++hi;
      lo = 0;
    } else {
      if (lo++ == 0) t_lo = s[i].t_ms;
      hi = 0;
    }
    if (!above && hi >= (e.surges == 0 ? 1u : 2u)) {
      above = true;
      ++e.surges;
    }
    if (above && lo >= 2) {
      above = false;
      if (e.surge_ms < 0) e.surge_ms = static_cast<int32_t>(t_lo);
    }
  }
  e.settled = !above;
  if (e.surge_ms < 0) e.surge_ms = e.surges == 0 ? 0 : static_cast<int32_t>(window_ms);
  return e;
}

void Trend::add(uint32_t surge_ms) {
  if (n_ == kTrendMax) {
    std::copy(ms_ + 1, ms_ + kTrendMax, ms_);
    --n_;
  }
  ms_[n_++] = static_cast<uint16_t>(std::min<uint32_t>(surge_ms, UINT16_MAX));
}

bool Trend::rising(size_t starts) const {
  if (starts < 2 || n_ < starts) return false;
  const size_t first = n_ - starts;
  size_t       steps = 0;
  for (size_t i = first + 1; i < n_; ++i) {
    if (ms_[i] < ms_[i - 1]) return false;
    steps += ms_[i] > ms_[i - 1];
  }
  return steps >= kTrendSteps && ms_[n_ - 1] - ms_[first] >= static_cast<int>(kResolutionMs);
}

StartFault start_fault(const Envelope& e, float baseline_ms, float margin, bool rising) {
  if (!e.settled) return StartFault::NeverSettled;
  if (e.surges > 1) return StartFault::Repeated;
  if (baseline_ms >= 0 &&
      static_cast<float>(e.surge_ms) > std::max(baseline_ms * margin, baseline_ms + kResolutionMs)) {
    return StartFault::Slow;
  }
  return rising ? StartFault::Trend : StartFault::None;
}

ShortCycle short_cycle(uint32_t starts, uint32_t cycles, uint32_t cycle_ms, uint32_t max_per_h,
                       uint32_t min_s) {
  if (starts > max_per_h) return ShortCycle::Rate;
  if (cycles >= kShortMinCycles && cycle_ms / cycles < min_s * 1000) return ShortCycle::Duration;
  return ShortCycle::None;
}

void CtPlausibility::reset() {
  for (Bucket& b : b_) b = Bucket{};
  have_ = false;
  rise_ = 0;
}

bool CtPlausibility::update(uint64_t t, float p1_psi, float rise_psi, uint32_t window_s) {
  const uint32_t step = window_s * 1000 / kBuckets;
  if (step != step_ms_) reset();
  step_ms_ = step;
  if (!have_) {
    p_ = p1_psi;
  } else {
    const float dt = static_cast<float>(t - last_);
    p_ += (p1_psi - p_) * dt / (dt + kSmoothMs);
  }
  have_               = true;
  last_               = t;
  const uint64_t slot = t / step + 1;
  Bucket&        b    = b_[slot % kBuckets];
  if (b.slot != slot) b = Bucket{slot, p_};
  b.low     = std::min(b.low, p_);
  float low = p_;
  for (const Bucket& x : b_) {
    if (x.slot != 0 && x.slot + kBuckets > slot) low = std::min(low, x.low);
  }
  rise_ = p_ - low;
  return rise_ > rise_psi;
}

}  // namespace aqualink::diagnostics

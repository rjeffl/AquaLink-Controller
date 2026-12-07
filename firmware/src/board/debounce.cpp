// SPDX-License-Identifier: MIT
//
// Digital input debounce (FR-DI3). Task FW-05. Arduino-free.

#include "board/debounce.h"

namespace aqualink::debounce {

Debouncer::Debouncer(const uint8_t (&samples)[kInputs]) {
  for (size_t i = 0; i < kInputs; ++i) samples_[i] = samples[i] == 0 ? 1 : samples[i];
}

void Debouncer::sample(uint8_t raw) {
  failures_          = 0;
  const uint8_t prev_stable = stable_;
  const uint8_t prev_valid  = valid_;
  for (size_t i = 0; i < kInputs; ++i) {
    const uint8_t bit = static_cast<uint8_t>(1u << i);
    if ((raw & bit) != (cand_ & bit)) {
      // A new candidate level starts its count.
      cand_     = static_cast<uint8_t>((cand_ & ~bit) | (raw & bit));
      count_[i] = 1;
    } else if (count_[i] < samples_[i]) {
      ++count_[i];
    }
    if (count_[i] >= samples_[i]) {
      stable_ = static_cast<uint8_t>((stable_ & ~bit) | (cand_ & bit));
      valid_ |= bit;
    }
  }
  if (stable_ != prev_stable || valid_ != prev_valid) ++change_seq_;
}

void Debouncer::readFailed() {
  ++total_failures_;
  if (failures_ < UINT16_MAX) ++failures_;
  if (failures_ >= kMaxReadFailures && valid_ != 0) {
    // The bus has been gone a second: nothing read is current. Start over.
    valid_  = 0;
    stable_ = 0;
    for (auto& c : count_) c = 0;
    ++change_seq_;
  }
}

}  // namespace aqualink::debounce

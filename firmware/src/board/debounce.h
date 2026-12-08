// SPDX-License-Identifier: MIT
//
// Digital input debounce (FR-DI3). Task FW-05.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The `io` task feeds it the raw IN1-IN8
// byte from board_read_inputs() at 25 Hz; logic reads the debounced byte.
//
// Each input changes only after `samples` consecutive reads agree on the new level. The
// EL3H4's 1 µs RC filter is no contact debounce. At boot an input is invalid until it has
// read the same level that many times, so nothing acts on a first, possibly torn, read.
//
// A failed I²C read holds the last debounced levels. kMaxReadFailures in a row (1 s at
// 25 Hz) marks every input invalid until the reads settle again; the integrator decides
// what invalid means for each consumer.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::debounce {

inline constexpr size_t   kInputs          = 8;
inline constexpr uint32_t kIoRateHz        = 25;
inline constexpr uint16_t kMaxReadFailures = 25;

// Consecutive agreeing samples, per input, at kIoRateHz. Compile-time on purpose: no
// config key may change a debounce (contract §4.6).
//   DI 5, valve branch:    2 (80 ms). Fast, so branch loss is known before DI 1 and DI 2
//                          read its effects (the interlock trusts them only after the
//                          branch is back for uv_sense_settle_s).
//   DI 1, DI 2, DI 4:      5 (200 ms). Contacts on the valve branch.
//   DI 3, mains sense:     5 (200 ms). FR-PW1's own timers sit on top.
//   DI 6-8, spare:         5 (200 ms).
inline constexpr uint8_t kDefaultSamples[kInputs] = {5, 5, 5, 5, 2, 5, 5, 5};

class Debouncer {
 public:
  explicit Debouncer(const uint8_t (&samples)[kInputs] = kDefaultSamples);

  // One read. Bit n is IN(n+1), at the level board_read_inputs() reports.
  void sample(uint8_t raw);
  // A read that failed on the bus.
  void readFailed();

  uint8_t  levels() const { return stable_; }  // debounced; 0 for an invalid input
  uint8_t  valid() const { return valid_; }    // bit set once that input has settled
  bool     level(size_t n) const { return n < kInputs && ((stable_ >> n) & 1); }
  bool     isValid(size_t n) const { return n < kInputs && ((valid_ >> n) & 1); }
  // Bumps whenever a debounced level or a valid bit changes.
  uint32_t changeSeq() const { return change_seq_; }
  uint16_t consecutiveFailures() const { return failures_; }
  uint32_t totalFailures() const { return total_failures_; }

 private:
  uint8_t  samples_[kInputs];
  uint8_t  count_[kInputs] = {};
  uint8_t  cand_           = 0;
  uint8_t  stable_         = 0;
  uint8_t  valid_          = 0;
  uint16_t failures_       = 0;
  uint32_t total_failures_ = 0;
  uint32_t change_seq_     = 0;
};

}  // namespace aqualink::debounce

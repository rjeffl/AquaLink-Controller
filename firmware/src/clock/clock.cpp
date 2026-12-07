// SPDX-License-Identifier: MIT
//
// Monotonic and wall-clock time (PRD §7.4). Task FW-02. Arduino-free.

#include "clock/clock.h"

namespace aqualink::clock {

const char* wire(WallSource s) {
  switch (s) {
    case WallSource::Rtc: return "rtc";
    case WallSource::Ntp: return "ntp";
    case WallSource::Console: return "console";
    default: return "none";
  }
}

void Clock::update(uint32_t tick_ms) {
  if (!started_) {
    // Monotonic time starts at the first tick, which is close to boot.
    started_   = true;
    last_tick_ = tick_ms;
    mono_ms_   = tick_ms;
    return;
  }
  // Unsigned subtraction is the elapsed time across a wrap too.
  mono_ms_ += static_cast<uint32_t>(tick_ms - last_tick_);
  last_tick_ = tick_ms;
}

bool Clock::setWall(int64_t unix_s, WallSource src, int64_t* step_s) {
  if (unix_s < kMinPlausibleUnix || src == WallSource::None) return false;
  int64_t before = unixS();
  if (step_s) *step_s = before == 0 ? 0 : unix_s - before;
  anchor_unix_ = unix_s;
  anchor_mono_ = mono_ms_;
  src_         = src;
  return true;
}

void Clock::clearWall() {
  src_         = WallSource::None;
  anchor_unix_ = 0;
  anchor_mono_ = 0;
}

int64_t Clock::unixS() const {
  if (src_ == WallSource::None) return 0;
  return anchor_unix_ + static_cast<int64_t>((mono_ms_ - anchor_mono_) / 1000);
}

}  // namespace aqualink::clock

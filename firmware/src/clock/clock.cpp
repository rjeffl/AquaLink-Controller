// SPDX-License-Identifier: MIT
//
// Monotonic and wall-clock time (PRD §7.4). Task FW-02. Arduino-free.

#include "clock/clock.h"

#include <cstdio>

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

int64_t unix_from_utc(int year, int month, int day, int hour, int minute, int second) {
  // Howard Hinnant's days_from_civil.
  const int64_t  y   = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
  const int64_t  era = (y >= 0 ? y : y - 399) / 400;
  const int64_t  yoe = y - era * 400;
  const int64_t  mp  = (month + 9) % 12;
  const int64_t  doy = (153 * mp + 2) / 5 + day - 1;
  const int64_t  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t  days = era * 146097 + doe - 719468;
  return days * 86400 + hour * 3600 + minute * 60 + second;
}

bool iso8601(int64_t unix_s, char* out, size_t cap) {
  if (cap > 0) out[0] = '\0';
  if (unix_s <= 0 || cap < 21) return false;
  // Howard Hinnant's civil_from_days.
  int64_t       days = unix_s / 86400;
  const int64_t sod  = unix_s % 86400;
  days += 719468;
  const int64_t  era = days / 146097;
  const unsigned doe = static_cast<unsigned>(days - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t  y   = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp  = (5 * doy + 2) / 153;
  const unsigned d   = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m   = mp < 10 ? mp + 3 : mp - 9;
  std::snprintf(out, cap, "%04lld-%02u-%02uT%02u:%02u:%02uZ",
                static_cast<long long>(y + (m <= 2 ? 1 : 0)), m, d,
                static_cast<unsigned>(sod / 3600), static_cast<unsigned>(sod % 3600 / 60),
                static_cast<unsigned>(sod % 60));
  return true;
}

}  // namespace aqualink::clock

// SPDX-License-Identifier: MIT
//
// Console password check (FR-DX6). Task FW-19. Arduino-free.

#include "service/auth.h"

#include <cstring>

namespace aqualink::auth {

bool equal(const char* given, const char* expected) {
  if (given == nullptr || expected == nullptr || expected[0] == '\0') return false;
  const size_t ng   = std::strlen(given);
  const size_t ne   = std::strlen(expected);
  unsigned     diff = static_cast<unsigned>(ng ^ ne);
  // Walk the expected length every time; a short `given` reads its own NUL, then wraps.
  for (size_t i = 0; i < ne; ++i) {
    const unsigned char g = ng == 0 ? 0 : static_cast<unsigned char>(given[i % ng]);
    diff |= g ^ static_cast<unsigned char>(expected[i]);
  }
  return diff == 0;
}

const char* wire(Result r) {
  switch (r) {
    case Result::Ok:     return "ok";
    case Result::Wrong:  return "wrong password";
    case Result::Locked: return "locked";
    case Result::Unset:  return "not set";
  }
  return "";
}

bool Gate::locked(uint32_t now_ms) const {
  return lock_ms_ != 0 && now_ms - lock_at_ < lock_ms_;
}

uint32_t Gate::lockedForS(uint32_t now_ms) const {
  if (!locked(now_ms)) return 0;
  return (lock_ms_ - (now_ms - lock_at_) + 999) / 1000;
}

Result Gate::attempt(const char* given, const char* expected, uint32_t now_ms) {
  if (expected == nullptr || expected[0] == '\0') return Result::Unset;
  if (locked(now_ms)) return Result::Locked;
  if (equal(given, expected)) {
    fails_     = 0;
    lock_ms_   = 0;
    next_lock_ = kFirstLockMs;
    return Result::Ok;
  }
  if (++fails_ >= kFailsPerLock) {
    fails_     = 0;
    lock_ms_   = next_lock_;
    lock_at_   = now_ms;
    next_lock_ = next_lock_ >= kMaxLockMs / 2 ? kMaxLockMs : next_lock_ * 2;
  }
  return Result::Wrong;
}

}  // namespace aqualink::auth

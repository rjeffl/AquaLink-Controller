// SPDX-License-Identifier: MIT
//
// Password check for the network console and OTA upload (FR-DX6, FR-C5). Task FW-19.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// The console runs on a trusted LAN, like the broker (contract §1.5), so the password
// travels as a line of text. What this adds is a limit on guessing: after kFailsPerLock
// wrong passwords the console refuses every attempt for a lockout that starts at
// kFirstLockMs and doubles each time, up to kMaxLockMs. A right password resets it. The
// lockout counts for the whole device, not per address. An unset password never matches.

#pragma once

#include <cstdint>

namespace aqualink::auth {

inline constexpr uint8_t  kFailsPerLock = 3;
inline constexpr uint32_t kFirstLockMs  = 30000;
inline constexpr uint32_t kMaxLockMs    = 15 * 60 * 1000;

// Compares without an early exit on the first differing byte. Empty `expected` is false.
bool equal(const char* given, const char* expected);

enum class Result : uint8_t { Ok, Wrong, Locked, Unset };
const char* wire(Result r);  // "ok" | "wrong password" | "locked" | "not set"

class Gate {
 public:
  Result attempt(const char* given, const char* expected, uint32_t now_ms);
  bool     locked(uint32_t now_ms) const;
  // Seconds left on a lockout, rounded up; 0 when not locked.
  uint32_t lockedForS(uint32_t now_ms) const;

 private:
  uint8_t  fails_     = 0;
  uint32_t lock_ms_   = 0;  // the lockout's length; 0 for none
  uint32_t lock_at_   = 0;
  uint32_t next_lock_ = kFirstLockMs;
};

}  // namespace aqualink::auth

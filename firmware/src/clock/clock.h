// SPDX-License-Identifier: MIT
//
// Monotonic time kept apart from wall-clock time (PRD §7.4). Task FW-02.
//
// ARDUINO-FREE: builds under env:native. The device feeds update() from millis().
//
// Monotonic time never steps: it counts from boot and extends the 32-bit millisecond tick
// past its 49.7-day wrap. Wall time is an anchor (unix seconds at a monotonic instant) set
// by the RTC at boot and by NTP later. A new anchor moves wall time only; durations,
// service life and cycle totals are measured on monotonic time, so an NTP step can't
// corrupt them.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::clock {

// One reading of both clocks, passed to logic so it never reads a clock itself.
struct Now {
  uint32_t mono_s;  // seconds since boot, never steps
  int64_t  unix_s;  // 0 = wall clock unknown
  uint32_t mono_ms = 0;  // since boot, wraps at 2^32: for spans under a minute (FR-UV9)
};

enum class WallSource : uint8_t { None, Rtc, Ntp, Console };

const char* wire(WallSource s);  // "none" | "rtc" | "ntp" | "console"

// Earliest wall time taken as real: 2025-01-01T00:00:00Z. An RTC that lost its backup
// reads earlier than this.
inline constexpr int64_t kMinPlausibleUnix = 1735689600;

// Unix seconds for a UTC calendar time (month 1-12), for the RTC's reading. No range check;
// setWall() rejects an implausible result.
int64_t unix_from_utc(int year, int month, int day, int hour, int minute, int second);

// "2026-12-06T14:03:12Z" into out (cap ≥ 21). False, and out empty, for unix_s ≤ 0.
bool iso8601(int64_t unix_s, char* out, size_t cap);

class Clock {
 public:
  // Feed the raw tick (milliseconds, wraps at 2^32). Call at least once per wrap period;
  // the logic task calls it every cycle. A tick that goes backwards is taken as one wrap.
  void update(uint32_t tick_ms);

  uint64_t monoMs() const { return mono_ms_; }
  uint32_t monoS() const { return static_cast<uint32_t>(mono_ms_ / 1000); }

  // Anchors wall time at the current monotonic instant. False, and nothing changes, if
  // unix_s is before kMinPlausibleUnix. Returns the step from the previous wall reading
  // through *step_s (0 when the wall was unknown) for the log.
  bool setWall(int64_t unix_s, WallSource src, int64_t* step_s = nullptr);
  void clearWall();

  bool       wallKnown() const { return src_ != WallSource::None; }
  WallSource wallSource() const { return src_; }
  int64_t    unixS() const;  // 0 if unknown

  Now now() const { return Now{monoS(), unixS(), static_cast<uint32_t>(mono_ms_)}; }

 private:
  uint64_t   mono_ms_     = 0;
  uint32_t   last_tick_   = 0;
  bool       started_     = false;
  int64_t    anchor_unix_ = 0;  // wall seconds at anchor_mono_ms_
  uint64_t   anchor_mono_ = 0;
  WallSource src_         = WallSource::None;
};

}  // namespace aqualink::clock

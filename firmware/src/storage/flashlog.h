// SPDX-License-Identifier: MIT
//
// The event ring and the log ring on the flash `storage` partition (D29, FR-A2, FR-DX5).
// Task FW-11. FW-17 adds high-rate captures in the rest of the partition.
//
// ARDUINO-FREE: builds under env:native. The `store` task owns the one instance.
//
// Flash wear is bounded twice: rings reuse sectors evenly, and each ring has a budget in
// bytes per second, so a message storm can't burn through the part. Past the budget, log
// lines are dropped and counted; so are events, except those that matter most (always_kept).
// At the budgets below every sector lasts 25 years or more at 100,000 erases.

#pragma once

#include <cstddef>
#include <cstdint>

#include "storage/events.h"
#include "storage/flash_ring.h"

namespace aqualink::storage {

// 1.875 MB partition: 128 KB of events (1,300 or more), 256 KB of log (about 2,500 lines),
// and 1.5 MB left for captures.
inline constexpr uint16_t kEventSectors  = 32;
inline constexpr uint16_t kLogSectors    = 64;
inline constexpr uint32_t kCaptureOffset = (kEventSectors + kLogSectors) * kSectorBytes;

// Token bucket in bytes.
class ByteBudget {
 public:
  ByteBudget(uint32_t burst, uint32_t per_s) : burst_(burst), per_s_(per_s), level_(burst) {}
  bool take(uint32_t bytes, uint32_t now_ms);

 private:
  uint32_t burst_;
  uint32_t per_s_;
  uint32_t level_;
  uint32_t last_ms_ = 0;
};

// Events the budget never drops: boots, safety alerts, panel actions and the broker link.
bool always_kept(const Event& e);

// True if a formatted log line ("12.345 I tag: ...") goes to the ring: info and above.
// Debug and trace are for the live stream, and console replies ("> ...") are never kept.
bool line_kept(const char* line, size_t len);

class FlashLog {
 public:
  static constexpr size_t kMaxOut = 192;  // the longest line nextLine() writes

  explicit FlashLog(FlashRegion& flash)
      : events_(flash, 0, kEventSectors, 'E'),
        log_(flash, kEventSectors * kSectorBytes, kLogSectors, 'L') {}

  // False if the partition can't be used; everything below then does nothing.
  bool begin();

  void event(const Event& e, uint32_t now_ms);
  // One formatted line, with or without its newline. `unix_s` 0 if unknown.
  void line(const char* text, size_t len, int64_t unix_s, uint32_t now_ms);

  // Reads the whole event ring.
  OutageSummary outage(clock::Now now);

  // One dump at a time: the last `count` entries (0 = all held), oldest first. Entries added
  // after it starts aren't included, so it always ends.
  enum class Which : uint8_t { Events, Log };
  void startDump(Which w, uint32_t count);
  bool dumping() const { return dumping_; }
  void cancelDump() { dumping_ = false; }
  // The next line, NUL-terminated with a newline, or false when the dump is done.
  bool nextLine(char* out, size_t cap, size_t* len);

  struct Stats {
    bool     ok;
    uint32_t events_first, events_next, events_dropped, event_failures;
    uint32_t log_first, log_next, log_dropped, log_failures;
    bool     torn;  // a write was cut off by the last reset
  };
  Stats stats();

 private:
  FlashRing  events_;
  FlashRing  log_;
  ByteBudget event_budget_{16384, 12};
  ByteBudget log_budget_{65536, 25};
  bool       ok_             = false;
  uint32_t   events_dropped_ = 0;  // since boot
  uint32_t   log_dropped_    = 0;
  uint32_t   unreported_     = 0;  // dropped events with no Suppressed record yet

  bool              dumping_ = false;
  Which             which_   = Which::Events;
  uint32_t          dump_end_ = 0;  // first sequence number not in the dump
  FlashRing::Cursor cur_{};
};

}  // namespace aqualink::storage

// SPDX-License-Identifier: MIT
//
// The event record, and the outage summary worked out from a run of them (FR-A2). Task FW-11.
//
// ARDUINO-FREE: builds under env:native.
//
// Events are the rare, discrete things worth finding after an outage: boots, alerts, UV and
// valve changes, commands, panel actions, the broker link and clock steps. High-rate data
// never goes here.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "logic/alerts.h"

namespace aqualink::storage {

// Stored in flash: never renumber.
enum class EventKind : uint8_t {
  Boot         = 1,
  AlertRaise   = 2,   // also a severity rise
  AlertResolve = 3,
  AlertAck     = 4,
  AlertClear   = 5,   // a safety latch, at the panel
  Uv           = 6,
  Valve        = 7,
  Command      = 8,
  Panel        = 9,
  Setting      = 10,
  LinkDown     = 11,  // the broker link is gone
  LinkUp       = 12,  // the broker has acknowledged the outage summary
  Clock        = 13,
  Reboot       = 14,  // about to restart on purpose
  Suppressed   = 15,  // events left out by the wear limit
};
const char* wire(EventKind k);  // "boot", "alert_raise", ... "?" if unknown

struct Event {
  static constexpr size_t kTextCap = 80;

  int64_t   unix_s = 0;  // 0 = unknown
  uint32_t  mono_s = 0;
  EventKind kind   = EventKind::Boot;
  uint8_t   alert  = 0;  // AlertId, for the alert kinds
  char      text[kTextCap] = {};
};

// printf into the text, cut to fit.
Event make_event(EventKind k, clock::Now now, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));

inline constexpr size_t kEventMaxBytes = 15 + Event::kTextCap - 1;
size_t encode_event(const Event& e, uint8_t* out, size_t cap);  // 0 if it doesn't fit
bool   decode_event(const uint8_t* in, size_t len, Event* e);

// "#412 2026-12-11T14:03:12Z up=86412 alert_raise uv_fault alarm: Not ready". No newline.
size_t format_event(uint32_t seq, const Event& e, char* out, size_t cap);

struct OutageSummary {
  bool     any       = false;  // false: the link hasn't been down since the last LinkUp
  bool     truncated = false;  // the ring no longer holds the start
  int64_t  start_unix = 0;     // 0 = unknown
  int64_t  duration_s = -1;    // -1 = unknown: a reboot in between and no wall clock
  uint32_t first_seq = 0;
  uint32_t last_seq  = 0;
  uint32_t events    = 0;      // not counting the link's own
  uint16_t boots     = 0;
  uint16_t raises[alerts::kAlertCount] = {};
};

// Feed it the ring oldest to newest, then finish(). It works from the events alone, so it
// covers an outage that a reboot or power loss interrupted. An outage runs from a LinkDown,
// or from a Boot when the last thing known was an up link, to now.
class OutageScan {
 public:
  void          feed(uint32_t seq, const Event& e);
  OutageSummary finish(clock::Now now);

 private:
  void start(uint32_t seq, const Event& e);

  OutageSummary s_{};
  bool          seen_any_    = false;
  bool          up_          = false;
  uint32_t      start_mono_  = 0;
  bool          same_boot_   = false;  // no Boot since the start
};

}  // namespace aqualink::storage

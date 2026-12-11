// SPDX-License-Identifier: MIT
//
// Event records and the outage summary. Task FW-11. Arduino-free.
//
// Record: unix_s i64 | mono_s u32 | kind u8 | alert u8 | text length u8 | text. Little-endian.

#include "storage/events.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace aqualink::storage {

namespace {
constexpr size_t kFixed = 15;
}

const char* wire(EventKind k) {
  switch (k) {
    case EventKind::Boot:         return "boot";
    case EventKind::AlertRaise:   return "alert_raise";
    case EventKind::AlertResolve: return "alert_resolve";
    case EventKind::AlertAck:     return "alert_ack";
    case EventKind::AlertClear:   return "alert_clear";
    case EventKind::Uv:           return "uv";
    case EventKind::Valve:        return "valve";
    case EventKind::Command:      return "command";
    case EventKind::Panel:        return "panel";
    case EventKind::Setting:      return "setting";
    case EventKind::LinkDown:     return "link_down";
    case EventKind::LinkUp:       return "link_up";
    case EventKind::Clock:        return "clock";
    case EventKind::Reboot:       return "reboot";
    case EventKind::Suppressed:   return "suppressed";
  }
  return "?";
}

Event make_event(EventKind k, clock::Now now, const char* fmt, ...) {
  Event e;
  e.kind   = k;
  e.unix_s = now.unix_s;
  e.mono_s = now.mono_s;
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(e.text, sizeof e.text, fmt, args);
  va_end(args);
  return e;
}

size_t encode_event(const Event& e, uint8_t* out, size_t cap) {
  const size_t n = strnlen(e.text, Event::kTextCap - 1);
  if (kFixed + n > cap) return 0;
  const uint64_t u = static_cast<uint64_t>(e.unix_s);
  for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(u >> (8 * i));
  for (int i = 0; i < 4; ++i) out[8 + i] = static_cast<uint8_t>(e.mono_s >> (8 * i));
  out[12] = static_cast<uint8_t>(e.kind);
  out[13] = e.alert;
  out[14] = static_cast<uint8_t>(n);
  std::memcpy(out + kFixed, e.text, n);
  return kFixed + n;
}

bool decode_event(const uint8_t* in, size_t len, Event* e) {
  if (len < kFixed || in[14] >= Event::kTextCap || len != kFixed + in[14]) return false;
  uint64_t u = 0;
  uint32_t m = 0;
  for (int i = 7; i >= 0; --i) u = (u << 8) | in[i];
  for (int i = 3; i >= 0; --i) m = (m << 8) | in[8 + i];
  *e        = Event{};
  e->unix_s = static_cast<int64_t>(u);
  e->mono_s = m;
  e->kind   = static_cast<EventKind>(in[12]);
  e->alert  = in[13];
  std::memcpy(e->text, in + kFixed, in[14]);
  return true;
}

size_t format_event(uint32_t seq, const Event& e, char* out, size_t cap) {
  char ts[24];
  if (!clock::iso8601(e.unix_s, ts, sizeof ts)) std::snprintf(ts, sizeof ts, "-");
  const int n = std::snprintf(out, cap, "#%u %s up=%u %s %s", static_cast<unsigned>(seq), ts,
                              static_cast<unsigned>(e.mono_s), wire(e.kind), e.text);
  return n < 0 ? 0 : std::min(static_cast<size_t>(n), cap - 1);
}

void OutageScan::start(uint32_t seq, const Event& e) {
  s_            = OutageSummary{};
  s_.any        = true;
  s_.first_seq  = seq;
  s_.start_unix = e.unix_s;
  start_mono_   = e.mono_s;
  same_boot_    = true;
  up_           = false;
}

void OutageScan::feed(uint32_t seq, const Event& e) {
  const bool first = !seen_any_;
  seen_any_        = true;
  if (e.kind == EventKind::LinkUp) {
    s_  = OutageSummary{};
    up_ = true;
    return;
  }
  const bool boot = e.kind == EventKind::Boot;
  const bool down = e.kind == EventKind::LinkDown;
  if (first) {
    // No LinkUp before it, so the oldest event starts the outage. Unless it's the first event
    // ever, or a LinkDown, the real start has been overwritten.
    start(seq, e);
    s_.truncated = seq != 1 && !down;
  } else if (up_) {
    if (!boot && !down) return;  // the link was up: reported live
    start(seq, e);
  } else if (boot) {
    same_boot_ = false;
  }
  s_.last_seq = seq;
  if (down) return;
  ++s_.events;
  if (boot) ++s_.boots;
  if (e.kind == EventKind::AlertRaise && e.alert < alerts::kAlertCount) ++s_.raises[e.alert];
}

OutageSummary OutageScan::finish(clock::Now now) {
  OutageSummary s = s_;
  if (!s.any) return s;
  if (same_boot_ && now.mono_s >= start_mono_) {
    s.duration_s = now.mono_s - start_mono_;
    if (s.start_unix == 0 && now.unix_s != 0) s.start_unix = now.unix_s - s.duration_s;
  } else if (s.start_unix != 0 && now.unix_s >= s.start_unix) {
    s.duration_s = now.unix_s - s.start_unix;
  }
  return s;
}

}  // namespace aqualink::storage

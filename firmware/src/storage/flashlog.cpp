// SPDX-License-Identifier: MIT
//
// The event and log rings. Task FW-11. Arduino-free.
//
// Log record: unix_s u32 (0 unknown) | the line without its newline.

#include "storage/flashlog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace aqualink::storage {

namespace {
constexpr uint32_t kOverhead = 16;  // record header and padding, at most
}

bool ByteBudget::take(uint32_t bytes, uint32_t now_ms) {
  // Whole seconds only, so no fraction is lost between calls.
  const uint32_t s = (now_ms - last_ms_) / 1000;
  last_ms_ += s * 1000;
  level_ = static_cast<uint32_t>(
      std::min<uint64_t>(burst_, level_ + static_cast<uint64_t>(s) * per_s_));
  if (bytes > level_) return false;
  level_ -= bytes;
  return true;
}

bool always_kept(const Event& e) {
  switch (e.kind) {
    case EventKind::Boot:
    case EventKind::AlertClear:
    case EventKind::Panel:
    case EventKind::LinkDown:
    case EventKind::LinkUp:
    case EventKind::Reboot:
      return true;
    case EventKind::AlertRaise:
      return e.alert < alerts::kAlertCount &&
             alerts::info(static_cast<alerts::AlertId>(e.alert)).cls == alerts::AlertClass::Safety;
    default:
      return false;
  }
}

bool line_kept(const char* line, size_t len) {
  const char* sp = static_cast<const char*>(std::memchr(line, ' ', len));
  if (sp == nullptr || sp == line || sp + 2 >= line + len || sp[2] != ' ') return false;
  return line[0] != '>' && (sp[1] == 'I' || sp[1] == 'W' || sp[1] == 'E');
}

bool FlashLog::begin() {
  const bool e = events_.begin();
  const bool l = log_.begin();
  ok_          = e && l;
  return ok_;
}

void FlashLog::event(const Event& e, uint32_t now_ms) {
  if (!ok_) return;
  uint8_t      buf[kEventMaxBytes];
  const size_t n    = encode_event(e, buf, sizeof buf);
  // A Suppressed record that has to go first is paid for too.
  const size_t cost = n + kOverhead + (unreported_ > 0 ? 48 : 0);
  const bool   room = event_budget_.take(static_cast<uint32_t>(cost), now_ms);
  if (!room && !always_kept(e)) {
    ++events_dropped_;
    ++unreported_;
    return;
  }
  if (unreported_ > 0) {
    const Event  s = make_event(EventKind::Suppressed, clock::Now{e.mono_s, e.unix_s}, "count=%u",
                                static_cast<unsigned>(unreported_));
    uint8_t      sb[kEventMaxBytes];
    const size_t sn = encode_event(s, sb, sizeof sb);
    if (events_.append(sb, sn)) unreported_ = 0;
  }
  if (!events_.append(buf, n)) ++events_dropped_;
}

void FlashLog::line(const char* text, size_t len, int64_t unix_s, uint32_t now_ms) {
  if (!ok_) return;
  while (len > 0 && text[len - 1] == '\n') --len;
  if (len == 0) return;
  uint8_t buf[FlashRing::kMaxPayload];
  len = std::min(len, sizeof buf - 4);
  if (!log_budget_.take(static_cast<uint32_t>(len + 4 + kOverhead), now_ms)) {
    ++log_dropped_;
    return;
  }
  const uint32_t u = unix_s > 0 ? static_cast<uint32_t>(unix_s) : 0;
  for (int i = 0; i < 4; ++i) buf[i] = static_cast<uint8_t>(u >> (8 * i));
  std::memcpy(buf + 4, text, len);
  if (!log_.append(buf, len + 4)) ++log_dropped_;
}

OutageSummary FlashLog::outage(clock::Now now) {
  OutageScan        scan;
  FlashRing::Cursor c = events_.from(0);
  uint8_t           buf[kEventMaxBytes];
  size_t            len = 0;
  uint32_t          seq = 0;
  Event             e;
  while (events_.next(c, buf, sizeof buf, &len, &seq)) {
    if (decode_event(buf, len, &e)) scan.feed(seq, e);
  }
  return scan.finish(now);
}

void FlashLog::startDump(Which w, uint32_t count) {
  FlashRing& r = w == Which::Events ? events_ : log_;
  which_       = w;
  dump_end_    = r.nextSeq();
  cur_         = r.from(count == 0 || count >= dump_end_ ? 0 : dump_end_ - count);
  dumping_     = true;
}

bool FlashLog::nextLine(char* out, size_t cap, size_t* len) {
  if (!dumping_) return false;
  FlashRing& r = which_ == Which::Events ? events_ : log_;
  uint8_t    buf[FlashRing::kMaxPayload];
  size_t     n   = 0;
  uint32_t   seq = 0;
  while (r.next(cur_, buf, sizeof buf, &n, &seq) && seq < dump_end_) {
    size_t w = 0;
    if (which_ == Which::Events) {
      Event e;
      if (!decode_event(buf, n, &e)) continue;
      w = format_event(seq, e, out, cap - 1);
    } else {
      if (n <= 4) continue;
      uint32_t u = 0;
      for (int i = 3; i >= 0; --i) u = (u << 8) | buf[i];
      char ts[24];
      if (!clock::iso8601(u, ts, sizeof ts)) std::snprintf(ts, sizeof ts, "-");
      const int m = std::snprintf(out, cap - 1, "%s %.*s", ts, static_cast<int>(n - 4),
                                  reinterpret_cast<const char*>(buf + 4));
      w = m < 0 ? 0 : std::min(static_cast<size_t>(m), cap - 2);
    }
    out[w++] = '\n';
    out[w]   = '\0';
    *len     = w;
    return true;
  }
  dumping_ = false;
  return false;
}

FlashLog::Stats FlashLog::stats() {
  return Stats{ok_,
               events_.firstSeq(), events_.nextSeq(), events_dropped_, events_.failures(),
               log_.firstSeq(),    log_.nextSeq(),    log_dropped_,    log_.failures(),
               events_.tornAtBoot() || log_.tornAtBoot()};
}

}  // namespace aqualink::storage

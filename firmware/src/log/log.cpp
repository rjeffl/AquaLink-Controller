// SPDX-License-Identifier: MIT
//
// Structured logging (FR-DX5). Task FW-01. Arduino-free.

#include "log/log.h"

#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace aqualink::log {
namespace {

std::atomic<uint8_t> g_level{static_cast<uint8_t>(Level::Info)};
std::atomic<Clock>   g_clock{nullptr};
std::atomic<Sink>    g_sink{nullptr};

size_t vformat(char* out, size_t cap, uint32_t uptime_ms, Level lv, const char* tag,
               const char* fmt, va_list args) {
  if (cap == 0) return 0;
  if (cap < 3) {  // room for nothing but the newline
    out[0] = '\n';
    out[cap - 1] = '\0';
    return cap - 1;
  }
  // Reserve the last two bytes for "\n\0".
  const size_t body = cap - 2;
  int          n    = std::snprintf(out, body + 1, "%lu.%03lu %c %s: ",
                                    static_cast<unsigned long>(uptime_ms / 1000),
                                    static_cast<unsigned long>(uptime_ms % 1000),
                                    level_letter(lv), tag != nullptr ? tag : "-");
  size_t len = n < 0 ? 0 : static_cast<size_t>(n);
  bool   cut = len > body;
  if (!cut) {
    const int m = std::vsnprintf(out + len, body + 1 - len, fmt, args);
    if (m > 0) {
      len += static_cast<size_t>(m);
      cut = len > body;
    }
  }
  if (cut) {
    len          = body;
    out[len - 1] = '~';
  }
  out[len++] = '\n';
  out[len]   = '\0';
  return len;
}

}  // namespace

void set_clock(Clock clock) { g_clock.store(clock); }
void set_sink(Sink sink) { g_sink.store(sink); }

void  set_level(Level lv) { g_level.store(static_cast<uint8_t>(lv)); }
Level level() { return static_cast<Level>(g_level.load()); }
bool  enabled(Level lv) { return static_cast<uint8_t>(lv) <= g_level.load(); }

char level_letter(Level lv) {
  switch (lv) {
    case Level::Error: return 'E';
    case Level::Warn:  return 'W';
    case Level::Info:  return 'I';
    case Level::Debug: return 'D';
    case Level::Trace: return 'T';
  }
  return '?';
}

bool parse_level(const char* text, Level* out) {
  static constexpr struct {
    const char* name;
    Level       level;
  } kNames[] = {{"error", Level::Error}, {"warn", Level::Warn},   {"info", Level::Info},
                {"debug", Level::Debug}, {"trace", Level::Trace}};
  if (text == nullptr) return false;
  char lower[8];
  size_t i = 0;
  for (; text[i] != '\0'; ++i) {
    if (i + 1 >= sizeof(lower)) return false;
    lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
  }
  lower[i] = '\0';
  for (const auto& n : kNames) {
    if (std::strcmp(lower, n.name) == 0) {
      *out = n.level;
      return true;
    }
  }
  return false;
}

size_t format_line(char* out, size_t cap, uint32_t uptime_ms, Level lv, const char* tag,
                   const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  const size_t n = vformat(out, cap, uptime_ms, lv, tag, fmt, args);
  va_end(args);
  return n;
}

void write(Level lv, const char* tag, const char* fmt, ...) {
  const Sink sink = g_sink.load();
  if (sink == nullptr || !enabled(lv)) return;
  const Clock clock = g_clock.load();
  char        line[kMaxLine];
  va_list     args;
  va_start(args, fmt);
  const size_t n = vformat(line, sizeof(line), clock != nullptr ? clock() : 0, lv, tag, fmt, args);
  va_end(args);
  sink(line, n);
}

}  // namespace aqualink::log

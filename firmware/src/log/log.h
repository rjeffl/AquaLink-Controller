// SPDX-License-Identifier: MIT
//
// Structured logging with a runtime level (FR-DX5). Task FW-01.
//
// ARDUINO-FREE: builds under env:native. The device supplies the clock and the sink.
//
// A line is `<uptime s.mmm> <L> <tag>: <message>`, for example
//   `12.345 I boot: reset=power_on relays_off=ok`
// Messages are key=value pairs where they carry values, so a console capture can be
// grepped and parsed. A line longer than kMaxLine is cut and ends in `~`.
//
// Once the tasks start, the device sink is a queue the comms task drains (app/tasks.cpp),
// so no caller blocks on the serial port (§7.2). A full queue drops the line and counts it.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::log {

enum class Level : uint8_t { Error = 0, Warn = 1, Info = 2, Debug = 3, Trace = 4 };

inline constexpr size_t kMaxLine = 160;  // bytes, newline included

using Clock = uint32_t (*)();                          // milliseconds since boot
using Sink  = void (*)(const char* line, size_t len);  // one whole line, newline included

void set_clock(Clock clock);
void set_sink(Sink sink);

// Lines above this level are dropped before formatting. Default Info.
void  set_level(Level level);
Level level();
bool  enabled(Level level);

// One letter per level: E W I D T.
char level_letter(Level level);

// "error", "warn", "info", "debug" or "trace", any case. False, and *out unchanged, for
// anything else. For the console's level command.
bool parse_level(const char* text, Level* out);

// Formats one line into `out`, always NUL-terminated, newline included. Returns its length.
size_t format_line(char* out, size_t cap, uint32_t uptime_ms, Level level, const char* tag,
                   const char* fmt, ...) __attribute__((format(printf, 6, 7)));

// Formats and sends one line, if `level` is enabled and a sink is set.
void write(Level level, const char* tag, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));

}  // namespace aqualink::log

#define LOG_E(tag, ...) ::aqualink::log::write(::aqualink::log::Level::Error, tag, __VA_ARGS__)
#define LOG_W(tag, ...) ::aqualink::log::write(::aqualink::log::Level::Warn, tag, __VA_ARGS__)
#define LOG_I(tag, ...) ::aqualink::log::write(::aqualink::log::Level::Info, tag, __VA_ARGS__)
#define LOG_D(tag, ...) ::aqualink::log::write(::aqualink::log::Level::Debug, tag, __VA_ARGS__)
#define LOG_T(tag, ...) ::aqualink::log::write(::aqualink::log::Level::Trace, tag, __VA_ARGS__)

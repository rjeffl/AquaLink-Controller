// SPDX-License-Identifier: MIT
//
// The TCP service console on the LAN (FR-DX6) and the OTA upload it carries (FR-C5).
// Task FW-19; FW-20 adds BLE. ESP32 only: the decisions it makes are in service/auth and
// service/ota_update, tested on the host.
//
// One session at a time on kPort; a second connection is told "busy" and closed. A session
// starts by asking for the console password (config, set over USB first). Then each line
// goes to the same command handler as the serial console, and the session sees every
// console reply. `log on` adds the log stream. Separate from MQTT, so HA can't drive it.
// No command here or in the handler clears a safety latch (FR-A6).
//
// `ota begin` switches the session to binary until the image has arrived (service/ota_update).
//
// The comms task is the only caller.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::netcon {

inline constexpr uint16_t kPort          = 2323;
inline constexpr uint32_t kLoginIdleMs   = 60 * 1000;
inline constexpr uint32_t kSessionIdleMs = 15 * 60 * 1000;

// A line from the session, without its newline.
using LineHandler = void (*)(const char* line);

enum class Event : uint8_t { None, OtaDone };

// Each comms pass, with Wi-Fi up. `password` is the console password ("" if unset).
Event service(uint32_t now_ms, const char* password, LineHandler handler);

// Wi-Fi went down or the settings changed: drops the session and stops listening.
void stop();

// A finished log or reply line, newline included. A reply starts with "> " and goes to an
// authenticated session; a log line goes only while `log on`.
void on_line(const char* line, size_t len);
// One line of a dump the session asked for, sent whether or not the log stream is on.
void on_dump(const char* line, size_t len);

void set_stream(bool on);
// Ends the session after its pending output (`quit`).
void close_session();
bool session_open();

// Starts an upload on the session. False with *reason if it can't.
bool        ota_begin(uint32_t size, const uint8_t (&sig)[64], uint32_t now_ms, const char** reason);
// "idle", "receiving 123456/1048576", "done", "failed: <reason>".
void        ota_status(char* out, size_t cap);

}  // namespace aqualink::netcon

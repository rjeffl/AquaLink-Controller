// SPDX-License-Identifier: MIT
//
// TCP service console (FR-DX6) and its OTA upload (FR-C5). Task FW-19.

#include "service/console.h"

#include <WiFi.h>

#include <cstdio>
#include <cstring>

#include "log/log.h"
#include "service/auth.h"
#include "service/ota_esp.h"
#include "service/ota_update.h"

namespace aqualink::netcon {

namespace {

enum class Mode : uint8_t { Login, Lines, Binary };

WiFiServer       g_server(kPort);
WiFiClient       g_client;
bool             g_listening = false;
bool             g_open      = false;
bool             g_closing   = false;
Mode             g_mode      = Mode::Login;
bool             g_stream    = false;
uint32_t         g_last_ms   = 0;
char             g_line[256];
size_t           g_len = 0;
auth::Gate       g_gate;
ota::EspSlot     g_slot;
ota::EspSha256   g_hash;
ota::EspVerifier g_verifier;
ota::Receiver    g_rx(g_slot, g_hash, g_verifier);

void send(const char* text) {
  if (g_open && g_client.connected()) g_client.print(text);
}

void end_session(const char* why) {
  if (g_mode == Mode::Binary) g_rx.cancel("session closed");
  if (g_open) {
    g_client.stop();
    LOG_I("netcon", "session closed why=%s", why);
  }
  g_open    = false;
  g_closing = false;
  g_mode    = Mode::Login;
  g_stream  = false;
  g_len     = 0;
}

void accept(uint32_t now_ms, const char* password) {
  WiFiClient c = g_server.available();
  if (!c) return;
  if (g_open) {
    c.print("busy: one session at a time\n");
    c.stop();
    return;
  }
  g_client = c;
  g_client.setNoDelay(true);
  g_open    = true;
  g_mode    = Mode::Login;
  g_last_ms = now_ms;
  g_len     = 0;
  LOG_I("netcon", "session from %s", g_client.remoteIP().toString().c_str());
  if (password[0] == '\0') {
    send("console password not set; set it over USB: console password <p> confirm\n");
    end_session("unset");
  } else if (g_gate.locked(now_ms)) {
    char m[64];
    snprintf(m, sizeof m, "locked for %u s\n", static_cast<unsigned>(g_gate.lockedForS(now_ms)));
    send(m);
    end_session("locked");
  } else {
    send("AquaLink console. Password:\n");
  }
}

void login(const char* line, uint32_t now_ms, const char* password) {
  const auth::Result r = g_gate.attempt(line, password, now_ms);
  if (r == auth::Result::Ok) {
    g_mode = Mode::Lines;
    LOG_I("netcon", "login ok");
    send("ok. help lists commands; latched faults clear only at the panel\n");
    return;
  }
  LOG_W("netcon", "login %s", auth::wire(r));
  send(r == auth::Result::Wrong ? "wrong password\n" : "refused\n");
  if (g_gate.locked(now_ms) || r != auth::Result::Wrong) end_session("login");
}

void ota_report() {
  if (g_rx.state() == ota::State::Done) {
    LOG_W("netcon", "ota image verified, %u bytes; rebooting into it", static_cast<unsigned>(g_rx.size()));
    send("> ota ok: image verified, rebooting\n");
  } else {
    LOG_E("netcon", "ota failed reason=%s", g_rx.reason());
    char m[96];
    snprintf(m, sizeof m, "> ota failed: %s\n", g_rx.reason());
    send(m);
  }
}

}  // namespace

Event service(uint32_t now_ms, const char* password, LineHandler handler) {
  if (!g_listening) {
    g_server.begin();
    g_server.setNoDelay(true);
    g_listening = true;
    LOG_I("netcon", "listening port=%u", static_cast<unsigned>(kPort));
  }
  // `quit` closes on the pass after, once comms has sent the reply.
  if (g_closing) end_session("quit");
  accept(now_ms, password);
  if (!g_open) return Event::None;
  if (!g_client.connected()) {
    end_session("peer");
    return Event::None;
  }

  Event ev = Event::None;
  if (g_mode == Mode::Binary) {
    uint8_t buf[1024];
    // Up to 32 KB a pass, so the rest of comms keeps running during an upload.
    for (int i = 0; i < 32 && g_rx.state() == ota::State::Receiving; ++i) {
      const int avail = g_client.available();
      if (avail <= 0) break;
      const int n = g_client.read(buf, avail < static_cast<int>(sizeof buf) ? avail : sizeof buf);
      if (n <= 0) break;
      g_rx.feed(buf, static_cast<size_t>(n), now_ms);
      g_last_ms = now_ms;
    }
    g_rx.poll(now_ms);
    if (g_rx.state() != ota::State::Receiving) {
      ota_report();
      g_mode = Mode::Lines;
      if (g_rx.state() == ota::State::Done) ev = Event::OtaDone;
    }
    return ev;
  }

  while (g_mode != Mode::Binary && g_client.available() > 0) {
    const int ch = g_client.read();
    if (ch < 0) break;
    g_last_ms = now_ms;
    if (ch == '\r') continue;
    if (ch != '\n') {
      if (g_len + 1 < sizeof g_line) g_line[g_len++] = static_cast<char>(ch);
      continue;
    }
    g_line[g_len] = '\0';
    g_len         = 0;
    if (g_mode == Mode::Login) {
      login(g_line, now_ms, password);
      if (!g_open) return Event::None;
    } else {
      handler(g_line);  // may call ota_begin, which switches to Binary
    }
  }

  const uint32_t idle = g_mode == Mode::Login ? kLoginIdleMs : kSessionIdleMs;
  if (g_mode != Mode::Binary && now_ms - g_last_ms >= idle) {
    send("idle timeout\n");
    end_session("idle");
  }
  return ev;
}

void stop() {
  end_session("network down");
  if (g_listening) {
    g_server.end();
    g_listening = false;
  }
}

void on_line(const char* line, size_t len) {
  if (!g_open || g_mode == Mode::Login || !g_client.connected()) return;
  const bool reply = len >= 2 && line[0] == '>' && line[1] == ' ';
  if (reply || g_stream) g_client.write(reinterpret_cast<const uint8_t*>(line), len);
}

void on_dump(const char* line, size_t len) {
  if (session_open() && g_client.connected()) {
    g_client.write(reinterpret_cast<const uint8_t*>(line), len);
  }
}

void set_stream(bool on) { g_stream = on; }
void close_session() { g_closing = true; }
bool session_open() { return g_open && g_mode != Mode::Login; }

bool ota_begin(uint32_t size, const uint8_t (&sig)[64], uint32_t now_ms, const char** reason) {
  if (!session_open()) {
    *reason = "network console only";
    return false;
  }
  g_rx.reset();
  if (!g_rx.begin(size, sig, now_ms)) {
    *reason = g_rx.reason();
    return false;
  }
  g_mode = Mode::Binary;
  LOG_W("netcon", "ota upload started size=%u into the other slot", static_cast<unsigned>(size));
  return true;
}

void ota_status(char* out, size_t cap) {
  switch (g_rx.state()) {
    case ota::State::Idle:
      snprintf(out, cap, "idle");
      break;
    case ota::State::Receiving:
      snprintf(out, cap, "receiving %u/%u", static_cast<unsigned>(g_rx.received()),
               static_cast<unsigned>(g_rx.size()));
      break;
    case ota::State::Done:
      snprintf(out, cap, "done");
      break;
    case ota::State::Failed:
      snprintf(out, cap, "failed: %s", g_rx.reason());
      break;
  }
}

}  // namespace aqualink::netcon

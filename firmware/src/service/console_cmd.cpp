// SPDX-License-Identifier: MIT
//
// Serial console line commands. Task FW-06. Arduino-free.

#include "service/console_cmd.h"

#include <cstdlib>
#include <cstring>

#include "config/config.h"
#include "logic/interlock.h"

namespace aqualink::console {

namespace {

constexpr size_t kMaxWords = 6;
constexpr size_t kMaxLine  = 256;

struct Words {
  char        buf[kMaxLine];
  const char* w[kMaxWords] = {};
  size_t      n            = 0;
  bool        too_many     = false;
};

Words split(const char* line) {
  Words  out;
  size_t len = std::strlen(line);
  if (len >= sizeof out.buf) len = sizeof out.buf - 1;
  std::memcpy(out.buf, line, len);
  out.buf[len] = '\0';
  char* p      = out.buf;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == '\r') *p++ = '\0';
    if (*p == '\0') break;
    if (out.n == kMaxWords) {
      out.too_many = true;
      break;
    }
    out.w[out.n++] = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r') ++p;
  }
  return out;
}

bool is(const char* a, const char* b) { return a != nullptr && std::strcmp(a, b) == 0; }

Command unknown() {
  Command c;
  c.kind = Kind::Unknown;
  return c;
}

// "good"/"ok"/"on" = 1, "bad"/"blown"/"cut"/"open"/"off" = 0, per knob.
bool sim_value(SimKnob k, const char* v, uint8_t* out) {
  const char* yes = nullptr;
  const char* no  = nullptr;
  switch (k) {
    case SimKnob::Lamp:  yes = "good"; no = "bad";   break;
    case SimKnob::Fuse:  yes = "ok";   no = "blown"; break;
    case SimKnob::Wire:  yes = "ok";   no = "cut";   break;
    case SimKnob::Nc:    yes = "ok";   no = "open";  break;
    case SimKnob::Pump:
    case SimKnob::Mains: yes = "on";   no = "off";   break;
  }
  if (is(v, yes)) { *out = 1; return true; }
  if (is(v, no))  { *out = 0; return true; }
  return false;
}

}  // namespace

Command parse(const char* line) {
  const Words w = split(line == nullptr ? "" : line);
  Command     c;
  if (w.n == 0) return c;
  if (w.too_many) return unknown();
  const char* a = w.w[0];
  const char* b = w.n > 1 ? w.w[1] : nullptr;
  const char* d = w.n > 2 ? w.w[2] : nullptr;
  auto copy = [](char* dst, const char* src, size_t max) {
    if (src == nullptr) return true;
    if (std::strlen(src) > max) return false;
    std::strcpy(dst, src);
    return true;
  };

  if (w.n == 1) {
    if (is(a, "help"))   { c.kind = Kind::Help;   return c; }
    if (is(a, "status")) { c.kind = Kind::Status; return c; }
    if (is(a, "reboot")) { c.kind = Kind::Reboot; return c; }
    return unknown();
  }
  if (is(a, "uv") && w.n == 2) {
    c.kind = Kind::Uv;
    if (is(b, "on"))   { c.arg = static_cast<uint8_t>(interlock::UvCmd::On);   return c; }
    if (is(b, "off"))  { c.arg = static_cast<uint8_t>(interlock::UvCmd::Off);  return c; }
    if (is(b, "auto")) { c.arg = static_cast<uint8_t>(interlock::UvCmd::Auto); return c; }
    return unknown();
  }
  if (is(a, "valve") && w.n == 2) {
    c.kind = Kind::Valve;
    if (is(b, "open"))   { c.arg = static_cast<uint8_t>(interlock::ValveCmd::OpenRequest); return c; }
    if (is(b, "closed")) { c.arg = static_cast<uint8_t>(interlock::ValveCmd::Closed);      return c; }
    if (is(b, "auto"))   { c.arg = static_cast<uint8_t>(interlock::ValveCmd::Auto);        return c; }
    return unknown();
  }
  if (is(a, "lamp") && is(b, "replaced") && w.n == 2) {
    c.kind = Kind::LampReplaced;
    return c;
  }
  if (is(a, "ack") && w.n == 2) {
    if (is(b, "all")) {
      c.kind = Kind::AckAll;
      return c;
    }
    alerts::AlertId id;
    if (!alerts::parse_id(b, &id)) return unknown();
    c.kind  = Kind::Ack;
    c.alert = id;
    return c;
  }
  if (is(a, "control") && w.n == 3 && is(d, "confirm")) {
    c.kind = Kind::Control;
    if (is(b, "manual")) { c.arg = static_cast<uint8_t>(config::ControlMode::Manual); return c; }
    if (is(b, "auto"))   { c.arg = static_cast<uint8_t>(config::ControlMode::Auto);   return c; }
    return unknown();
  }
  if (is(a, "net")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::NetShow;
      return c;
    }
    if (is(b, "wifi") && (w.n == 3 || w.n == 4)) {
      c.kind = Kind::NetWifi;
      if (!copy(c.s1, w.w[2], config::kSsidMax) ||
          !copy(c.s2, w.n == 4 ? w.w[3] : nullptr, config::kSecretMax)) {
        return unknown();
      }
      return c;
    }
    if (is(b, "mqtt") && (w.n == 5 || w.n == 6)) {
      char*      end  = nullptr;
      const long port = std::strtol(w.w[3], &end, 10);
      if (end == w.w[3] || *end != '\0' || port < 1 || port > 65535) return unknown();
      c.kind = Kind::NetMqtt;
      c.port = static_cast<uint16_t>(port);
      if (!copy(c.s1, w.w[2], config::kHostMax) || !copy(c.s2, w.w[4], config::kUserMax) ||
          !copy(c.s3, w.n == 6 ? w.w[5] : nullptr, config::kSecretMax)) {
        return unknown();
      }
      return c;
    }
    return unknown();
  }
  if (is(a, "sim") && w.n == 3) {
    static constexpr struct {
      const char* name;
      SimKnob     knob;
    } kKnobs[] = {{"lamp", SimKnob::Lamp}, {"fuse", SimKnob::Fuse}, {"wire", SimKnob::Wire},
                  {"nc", SimKnob::Nc},     {"pump", SimKnob::Pump}, {"mains", SimKnob::Mains}};
    for (const auto& k : kKnobs) {
      if (!is(b, k.name)) continue;
      uint8_t v = 0;
      if (!sim_value(k.knob, d, &v)) return unknown();
      c.kind = Kind::Sim;
      c.knob = k.knob;
      c.arg  = v;
      return c;
    }
    return unknown();
  }
  return unknown();
}

}  // namespace aqualink::console

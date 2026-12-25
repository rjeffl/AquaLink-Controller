// SPDX-License-Identifier: MIT
//
// Serial console line commands. Task FW-06. Arduino-free.

#include "service/console_cmd.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "comms/modbus.h"
#include "config/config.h"
#include "log/log.h"
#include "logic/commission.h"
#include "logic/interlock.h"
#include "service/ota_update.h"
#include "storage/capture.h"

namespace aqualink::console {

namespace {

constexpr size_t kMaxWords = 12;  // cal p1 + 8 points + confirm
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

// "good"/"ok"/"on" = 1, "bad"/"blown"/"cut"/"open"/"stuck"/"off" = 0, per knob.
bool sim_value(SimKnob k, const char* v, uint8_t* out) {
  const char* yes = nullptr;
  const char* no  = nullptr;
  switch (k) {
    case SimKnob::Lamp:  yes = "good"; no = "bad";   break;
    case SimKnob::Fuse:  yes = "ok";   no = "blown"; break;
    case SimKnob::Wire:  yes = "ok";   no = "cut";   break;
    case SimKnob::Nc:    yes = "ok";   no = "open";  break;
    case SimKnob::Contact: yes = "ok"; no = "stuck"; break;
    case SimKnob::Pump:
    case SimKnob::Mains: yes = "on";   no = "off";   break;
  }
  if (is(v, yes)) { *out = 1; return true; }
  if (is(v, no))  { *out = 0; return true; }
  return false;
}

// "1.25:42.5" -> a calibration point. Both parts finite.
bool cal_point(const char* s, config::CalPoint* out) {
  char*        end = nullptr;
  const double v   = std::strtod(s, &end);
  if (end == s || *end != ':') return false;
  const char*  q   = end + 1;
  const double psi = std::strtod(q, &end);
  if (end == q || *end != '\0' || !std::isfinite(v) || !std::isfinite(psi)) return false;
  out->volts = static_cast<float>(v);
  out->psi   = static_cast<float>(psi);
  return true;
}

bool channel(const char* s, uint8_t* out) {
  if (is(s, "p1")) { *out = 0; return true; }
  if (is(s, "p2")) { *out = 1; return true; }
  return false;
}

bool probe(const char* s, uint8_t* out) {
  if (is(s, "tank")) { *out = 0; return true; }
  if (is(s, "uv_chamber")) { *out = 1; return true; }
  if (is(s, "pipe_air")) { *out = 2; return true; }
  return false;
}

// Digits only, up to `max`.
bool whole(const char* s, uint32_t max, uint32_t* out) {
  if (s == nullptr || *s == '\0') return false;
  uint32_t v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9') return false;
    const uint32_t digit = static_cast<uint32_t>(*s - '0');
    if (v > (max - digit) / 10) return false;
    v = v * 10 + digit;
  }
  *out = v;
  return true;
}

// A whole finite number.
bool number(const char* s, float* out) {
  char*        end = nullptr;
  const double v   = std::strtod(s, &end);
  if (end == s || *end != '\0' || !std::isfinite(v)) return false;
  *out = static_cast<float>(v);
  return true;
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
    if (is(a, "quit"))   { c.kind = Kind::Quit;   return c; }
    return unknown();
  }
  const char* last      = w.w[w.n - 1];
  const bool  confirmed = is(last, "confirm");
  if (is(a, "system") && w.n == 2) {
    c.kind = Kind::System;
    if (is(b, "on"))  { c.arg = static_cast<uint8_t>(interlock::SystemCmd::On);  return c; }
    if (is(b, "off")) { c.arg = static_cast<uint8_t>(interlock::SystemCmd::Off); return c; }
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
  if (is(a, "reset")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::ResetShow;
      return c;
    }
    if (w.n != 4 || !confirmed) return unknown();
    if (is(b, "uv")) {
      c.kind = Kind::ResetUv;
      for (config::UvReset v : {config::UvReset::Off, config::UvReset::Hold}) {
        if (is(d, config::wire(v))) { c.arg = static_cast<uint8_t>(v); return c; }
      }
    }
    if (is(b, "valve")) {
      c.kind = Kind::ResetValve;
      for (config::ValveReset v : {config::ValveReset::Close, config::ValveReset::Reopen,
                                   config::ValveReset::Hold}) {
        if (is(d, config::wire(v))) { c.arg = static_cast<uint8_t>(v); return c; }
      }
    }
    return unknown();
  }
  if (is(a, "feature")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::FeatureShow;
      return c;
    }
    config::FeatureMode m;
    if (w.n != 4 || !confirmed || !config::parse_feature(b, &c.feature) ||
        !config::parse_feature_mode(d, &m)) {
      return unknown();
    }
    c.kind = Kind::FeatureSet;
    c.arg  = static_cast<uint8_t>(m);
    return c;
  }
  if (is(a, "spare")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::SpareShow;
      return c;
    }
    const bool on = is(d, "enable");
    if (w.n != 4 || !confirmed || !config::parse_spare(b, &c.spare) ||
        (!on && !is(d, "disable"))) {
      return unknown();
    }
    c.kind = Kind::SpareSet;
    c.arg  = on ? 1 : 0;
    return c;
  }
  if (is(a, "alert")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::AlertShow;
      return c;
    }
    if (w.n != 4 || !confirmed || !alerts::parse_id(b, &c.alert)) return unknown();
    for (config::AlertNotify v : {config::AlertNotify::Default, config::AlertNotify::LogOnly,
                                  config::AlertNotify::Notify}) {
      if (!is(d, config::wire(v))) continue;
      c.kind = Kind::AlertSet;  // a safety alert parses; the configuration refuses it
      c.arg  = static_cast<uint8_t>(v);
      return c;
    }
    return unknown();
  }
  if (is(a, "memory") && is(b, "show") && w.n == 2) {
    c.kind = Kind::MemoryShow;
    return c;
  }
  if (is(a, "pressure") && is(b, "show") && w.n == 2) {
    c.kind = Kind::PressureShow;
    return c;
  }
  if (is(b, "show") && w.n == 2) {
    static constexpr struct {
      const char* name;
      Kind        kind;
    } kModules[] = {{"droplet", Kind::DropletShow},         {"pump", Kind::PumpShow},
                    {"mains", Kind::MainsShow},             {"temperature", Kind::TemperatureShow},
                    {"leaks", Kind::LeaksShow},             {"capture", Kind::CaptureShow}};
    for (const auto& m : kModules) {
      if (!is(a, m.name)) continue;
      c.kind = m.kind;
      return c;
    }
  }
  if (is(a, "capture")) {
    if (is(b, "start") && w.n <= 3) {
      c.size = capture::kWindowDefaultS;
      if (d != nullptr && (!whole(d, capture::kWindowMaxS, &c.size) || c.size < capture::kWindowMinS)) {
        return unknown();
      }
      c.kind = Kind::CaptureStart;
      return c;
    }
    if (w.n == 2 && is(b, "stop")) { c.kind = Kind::CaptureStop; return c; }
    if (w.n == 2 && is(b, "list")) { c.kind = Kind::CaptureList; return c; }
    if (w.n == 3 && is(b, "get") && whole(d, UINT32_MAX, &c.size) && c.size != 0) {
      c.kind = Kind::CaptureGet;
      return c;
    }
    if (w.n == 4 && is(b, "delete") && confirmed &&
        (is(d, "all") || (whole(d, UINT32_MAX, &c.size) && c.size != 0))) {
      c.kind = Kind::CaptureDelete;
      return c;
    }
    return unknown();
  }
  if (is(a, "commission")) {
    for (commission::Hook h : {commission::Hook::Pump, commission::Hook::Drawdown,
                               commission::Hook::Decay}) {
      if (!is(b, commission::wire(h))) continue;
      c.arg = static_cast<uint8_t>(h);
      if (w.n == 2) { c.kind = Kind::CommissionShow; return c; }
      if (w.n == 4 && is(d, "start") && confirmed) { c.kind = Kind::CommissionStart; return c; }
    }
    return unknown();
  }
  if (is(a, "data") && is(b, "reset") && w.n == 3 && confirmed) {
    c.kind = Kind::DataReset;
    return c;
  }
  if (is(a, "net")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::NetShow;
      return c;
    }
    if (is(b, "wifi") && confirmed && (w.n == 4 || w.n == 5)) {
      c.kind = Kind::NetWifi;
      if (!copy(c.s1, w.w[2], config::kSsidMax) ||
          !copy(c.s2, w.n == 5 ? w.w[3] : nullptr, config::kSecretMax)) {
        return unknown();
      }
      return c;
    }
    if (is(b, "mqtt") && confirmed && (w.n == 6 || w.n == 7)) {
      char*      end  = nullptr;
      const long port = std::strtol(w.w[3], &end, 10);
      if (end == w.w[3] || *end != '\0' || port < 1 || port > 65535) return unknown();
      c.kind = Kind::NetMqtt;
      c.port = static_cast<uint16_t>(port);
      if (!copy(c.s1, w.w[2], config::kHostMax) || !copy(c.s2, w.w[4], config::kUserMax) ||
          !copy(c.s3, w.n == 7 ? w.w[5] : nullptr, config::kSecretMax)) {
        return unknown();
      }
      return c;
    }
    return unknown();
  }
  if (is(a, "device") && is(b, "id") && w.n == 4 && confirmed) {
    if (!copy(c.s1, d, config::kDeviceIdMax) || !config::valid_device_id(c.s1)) return unknown();
    c.kind = Kind::DeviceId;
    return c;
  }
  if (is(a, "droplet") && is(b, "prefix") && w.n == 4 && confirmed) {
    if (!copy(c.s1, d, config::kDropletPrefixMax) || !config::valid_droplet_prefix(c.s1)) {
      return unknown();
    }
    c.kind = Kind::DropletPrefix;
    return c;
  }
  if (is(a, "pump") && is(b, "gain") && w.n == 4 && confirmed) {
    if (!number(w.w[2], &c.value) || !config::valid_ct_gain(c.value)) return unknown();
    c.kind = Kind::PumpGain;
    return c;
  }
  if (is(a, "console") && is(b, "password") && w.n == 4 && confirmed) {
    // At least the minimum length here; empty can't be typed, so a set password stays set.
    if (!copy(c.s1, d, config::kConsolePassMax) || std::strlen(c.s1) < config::kConsolePassMin ||
        !config::valid_console_pass(c.s1)) {
      return unknown();
    }
    c.kind = Kind::ConsolePass;
    return c;
  }
  if (is(a, "cal")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::CalShow;
      return c;
    }
    if (probe(b, &c.arg)) {
      if (!confirmed) return unknown();
      if (is(d, "clear") && w.n == 4) {
        c.kind = Kind::TempCalClear;
        return c;
      }
      if (w.n != 5 && w.n != 6) return unknown();
      if (!number(d, &c.probe.r1) || !number(w.w[3], &c.probe.r2) ||
          (w.n == 6 && !number(w.w[4], &c.probe.offset_f)) || c.probe.r1 == 0 ||
          !config::valid_probe_cal(c.probe)) {
        return unknown();
      }
      c.kind = Kind::TempCalSet;
      return c;
    }
    if (!channel(b, &c.arg) || !confirmed || w.n < 4) return unknown();
    if (is(d, "clear") && w.n == 4) {
      c.kind = Kind::CalClear;
      return c;
    }
    const size_t n = w.n - 3;  // points between the channel and `confirm`
    if (n > config::kCalMaxPoints) return unknown();
    for (size_t i = 0; i < n; ++i) {
      if (!cal_point(w.w[2 + i], &c.cal.pts[i])) return unknown();
    }
    c.cal.n = static_cast<uint8_t>(n);
    if (!config::valid_cal(c.cal)) return unknown();
    c.kind = Kind::CalSet;
    return c;
  }
  if ((is(a, "log") || is(a, "events")) && is(b, "show") && w.n <= 3) {
    c.kind = is(a, "log") ? Kind::LogShow : Kind::EventsShow;
    c.size = kShowDefault;
    if (d != nullptr && !is(d, "all")) {
      char*               end = nullptr;
      const unsigned long n   = std::strtoul(d, &end, 10);
      if (end == d || *end != '\0' || d[0] == '-' || n == 0 || n > 1000000) return unknown();
      c.size = static_cast<uint32_t>(n);
    } else if (d != nullptr) {
      c.size = 0;
    }
    return c;
  }
  if (is(a, "storage") && is(b, "status") && w.n == 2) {
    c.kind = Kind::StorageStatus;
    return c;
  }
  if (is(a, "log") && w.n == 2) {
    if (is(b, "on") || is(b, "off")) {
      c.kind = Kind::LogStream;
      c.arg  = is(b, "on") ? 1 : 0;
      return c;
    }
    return unknown();
  }
  if (is(a, "log") && is(b, "level") && w.n == 3) {
    log::Level lv;
    if (!log::parse_level(d, &lv)) return unknown();
    c.kind = Kind::LogLevel;
    c.arg  = static_cast<uint8_t>(lv);
    return c;
  }
  if (is(a, "ota")) {
    if (is(b, "status") && w.n == 2) {
      c.kind = Kind::OtaStatus;
      return c;
    }
    if (is(b, "begin") && w.n == 5 && confirmed) {
      char*               end  = nullptr;
      const unsigned long size = std::strtoul(d, &end, 10);
      if (end == d || *end != '\0' || d[0] == '-' || size == 0 || size > 0xFFFFFFFFul) {
        return unknown();
      }
      if (!ota::parse_sig(w.w[3], c.sig)) return unknown();
      c.kind = Kind::OtaBegin;
      c.size = static_cast<uint32_t>(size);
      return c;
    }
    return unknown();
  }
  if (is(a, "modbus")) {
    if (is(b, "show") && w.n == 2) {
      c.kind = Kind::ModbusShow;
      return c;
    }
    // The module's current baud; it ends at 115200 (PRD §6.2, §6.3).
    if (is(b, "commission") && w.n == 4 && confirmed) {
      char*               end  = nullptr;
      const unsigned long baud = std::strtoul(d, &end, 10);
      if (end == d || *end != '\0' || d[0] == '-' || modbus::ws::baud_code(baud) < 0) {
        return unknown();
      }
      c.kind = Kind::ModbusCommission;
      c.size = static_cast<uint32_t>(baud);
      return c;
    }
    return unknown();
  }
  if (is(a, "sim") && w.n == 3) {
    static constexpr struct {
      const char* name;
      SimKnob     knob;
    } kKnobs[] = {{"lamp", SimKnob::Lamp}, {"fuse", SimKnob::Fuse}, {"wire", SimKnob::Wire},
                  {"nc", SimKnob::Nc},     {"pump", SimKnob::Pump}, {"mains", SimKnob::Mains},
                  {"contact", SimKnob::Contact}};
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

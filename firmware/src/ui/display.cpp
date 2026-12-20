// SPDX-License-Identifier: MIT
//
// Status pages (FR-UI1, FR-UI2). Task FW-08. Arduino-free.

#include "ui/display.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "logic/interlock.h"
#include "logic/lamp.h"

namespace aqualink::ui {

namespace {

// Writes row `r`, cut to kCols.
void row(Screen* s, size_t r, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
void row(Screen* s, size_t r, const char* fmt, ...) {
  if (r >= kRows) return;
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(s->line[r], sizeof s->line[r], fmt, ap);
  va_end(ap);
}

const char* rollup_word(alerts::Rollup r) {
  switch (r) {
    case alerts::Rollup::Fault:     return "FAULT";
    case alerts::Rollup::Attention: return "ATTN";
    case alerts::Rollup::Ok:        return "OK";
  }
  return "";
}

const char* tri(int8_t v, const char* on, const char* off) {
  return v < 0 ? "--" : v ? on : off;
}

bool has_pressure(const controller::Snapshot& n) {
  return n.features[static_cast<size_t>(config::Feature::Pressure)] != config::FeatureMode::Off;
}

struct Psi {
  char s[8];
};
Psi psi(bool valid, float v) {
  Psi p{"--"};
  if (valid) std::snprintf(p.s, sizeof p.s, "%.1f", static_cast<double>(v));
  return p;
}

void header(Screen* s, const View& v, const char* name) {
  if (v.snap == nullptr) {
    row(s, 0, "%s%s", name, v.sim ? " SIM" : "");
    return;
  }
  row(s, 0, "%s%s %s", name, v.sim ? " SIM" : "", rollup_word(v.snap->rollup));
  s->alert[0] = v.snap->rollup == alerts::Rollup::Fault;
}

void summary(Screen* s, const View& v) {
  header(s, v, "AquaLink");
  if (v.snap == nullptr) {
    row(s, 2, "Starting");
    return;
  }
  const controller::Snapshot& n = *v.snap;
  const bool uv_latch = n.uv.fault_latched || n.uv.sense_fault_latched;
  const bool v_latch  = n.valve.circuit_fault_latched || n.valve.branch_fault_latched;
  // A held change shows its countdown, unless a latch needs the row (FR-UV4, FR-V10).
  if (!uv_latch && n.uv.pending == interlock::Pending::Off) {
    row(s, 1, "UV off in %lds", static_cast<long>(n.uv.pending_s));
  } else {
    row(s, 1, "UV %s%s", interlock::wire(n.uv.state), uv_latch ? " LATCH" : "");
  }
  s->alert[1] = uv_latch;
  if (!v_latch && n.valve.pending_close) {
    row(s, 2, "Valve close in %lds", static_cast<long>(n.valve.pending_s));
  } else {
    row(s, 2, "Valve %s%s", interlock::wire(n.valve.state), v_latch ? " LATCH" : "");
  }
  s->alert[2] = v_latch;
  row(s, 3, "Pump %s", tri(n.pump_on, "on", "off"));
  if (has_pressure(n)) {
    const pressure::Channel* p = n.pressure.p;
    row(s, 4, "P1 %s P2 %s", psi(p[0].valid, p[0].psi).s, psi(p[1].valid, p[1].psi).s);
  } else {
    row(s, 4, "Pressure: no sensor");
  }
  row(s, 5, "Mode %s", config::wire(n.control_mode));
  if (n.shutdown_held) {
    row(s, 6, "SHUTDOWN (panel)");
    s->alert[6] = true;
  } else if (n.restart_s >= 0) {
    row(s, 6, "Restart in %lds", static_cast<long>(n.restart_s));
  } else if (!n.started) {
    row(s, 6, "Waiting for inputs");
  }
}

void pump(Screen* s, const View& v) {
  header(s, v, "Pump");
  if (v.snap == nullptr) return;
  const controller::Snapshot& n = *v.snap;
  row(s, 1, "Pump %s", tri(n.pump_on, "on", "off"));
  row(s, 2, "Mains %s", tri(n.mains, "on", "off"));
  if (has_pressure(n)) {  // P1 is at the tank
    row(s, 3, "Tank %s dP %s", psi(n.pressure.p[0].valid, n.pressure.p[0].psi).s,
        psi(n.pressure.dp_valid, n.pressure.dp).s);
  } else {
    row(s, 3, "Tank: no sensor");
  }
  row(s, 4, "Lamp %u.%u h", static_cast<unsigned>(n.lamp.lamp_h_tenths / 10),
      static_cast<unsigned>(n.lamp.lamp_h_tenths % 10));
  row(s, 5, "Lamp %u d %s", static_cast<unsigned>(n.lamp.lamp_d), lamp::wire(n.lamp.status));
  s->alert[5] = n.lamp.status == lamp::Status::Alarm;
  row(s, 6, "Lamp starts %u", static_cast<unsigned>(n.lamp.starts));
}

// The first record gets its title and reason; the rest a row each. '!' marks an alarm,
// '*' a warning. Titles run to 19 characters, so a latch shows in red, not as a word.
void alert_list(Screen* s, const View& v) {
  header(s, v, "Alerts");
  if (v.alert_count == 0) {
    row(s, 1, "No alerts");
    return;
  }
  constexpr size_t kLast = kRows - 2;  // the last list row; kRows - 1 is the prompt
  size_t r     = 1;
  size_t shown = 0;
  for (size_t i = 0; i < v.n_recs && r <= kLast; ++i) {
    // Leave the last row for "+N more" when more are listed than fit.
    if (r == kLast && v.alert_count - i > 1) break;
    const alerts::AlertRecord& a      = v.recs[i];
    const alerts::AlertInfo&   ai     = alerts::info(a.id);
    const bool                 safety = ai.cls == alerts::AlertClass::Safety;
    row(s, r, "%c%s%s", a.severity == alerts::Severity::Alarm ? '!' : '*', ai.title,
        a.acked ? " ack" : "");
    s->alert[r] = safety;  // a latch: red, and the prompt row offers C
    ++r;
    ++shown;
    if (i == 0 && a.reason[0] != '\0' && r < kLast) row(s, r++, " %s", a.reason);
  }
  if (shown < v.alert_count) {
    row(s, kLast, "+%u more", static_cast<unsigned>(v.alert_count - shown));
  }
}

void network(Screen* s, const View& v) {
  header(s, v, "Network");
  if (v.net == nullptr) {
    row(s, 1, "Starting");
    return;
  }
  const NetView& n = *v.net;
  if (!n.configured) {
    row(s, 1, "WiFi not set");
  } else if (n.wifi_up) {
    row(s, 1, "WiFi up %ld dBm", static_cast<long>(n.rssi_dbm));
  } else {
    row(s, 1, "WiFi down");
  }
  if (n.wifi_up) row(s, 2, "%s", n.ip);
  row(s, 3, "MQTT %s", n.mqtt_up ? "up" : "down");
  row(s, 4, "%s", n.device_id);
  row(s, 5, "%s", n.fw);
  if (v.snap != nullptr) {
    const uint32_t up = v.snap->mono_s;
    row(s, 6, "Up %ud %02u:%02u", static_cast<unsigned>(up / 86400),
        static_cast<unsigned>(up / 3600 % 24), static_cast<unsigned>(up / 60 % 60));
  }
}

// FR-A8: the two settings, what C would change them to, and what the last boot did.
void warm_reset(Screen* s, const View& v) {
  header(s, v, "Reset");
  if (v.snap == nullptr) return;
  const controller::ResetView& r = v.snap->reset;
  config::UvReset    uv    = r.uv_reset;
  config::ValveReset valve = r.valve_reset;
  row(s, 1, "UV %s", config::wire(uv));
  row(s, 2, "Valve %s", config::wire(valve));
  config::next_reset(&uv, &valve);
  row(s, 3, "C: UV %s", config::wire(uv));
  row(s, 4, "   valve %s", config::wire(valve));
  row(s, 5, "Was %s/%s", warm::wire(r.uv), warm::wire(r.valve));
  row(s, 6, "%s", warm::wire(r.reason));
}

// FR-C8: one feature's setting, and what C would change it to.
void feature_page(Screen* s, const View& v) {
  header(s, v, "Feature");
  if (v.snap == nullptr) return;
  const size_t i = static_cast<size_t>(v.feature);
  if (i >= config::kFeatureCount) return;
  const config::FeatureMode now  = v.snap->features[i];
  const config::FeatureMode next = config::next_mode(now);
  row(s, 1, "%s %u/%u", config::wire(v.feature), static_cast<unsigned>(i + 1),
      static_cast<unsigned>(config::kFeatureCount));
  row(s, 2, "Now %s", config::wire(now));
  row(s, 3, "C: %s", config::wire(next));
  // The one setting that can close the valve and cut UV (FR-PW4).
  if (v.feature == config::Feature::Mains) {
    row(s, 5, "On: water shuts off");
    row(s, 6, "if mains is lost");
  }
}

// FR-A9, FR-DI4: one spare's enable and state, and what C would change.
void spare_page(Screen* s, const View& v) {
  header(s, v, "Spare");
  if (v.snap == nullptr) return;
  const size_t i = static_cast<size_t>(v.spare);
  if (i >= config::kSpareCount) return;
  const controller::Snapshot& n     = *v.snap;
  const bool                  en    = n.spare_enabled[i];
  const uint8_t               relay = spare::relay_bit(v.spare);
  const uint8_t               input = spare::input_bit(v.spare);
  row(s, 1, "%s %u/%u", config::wire(v.spare), static_cast<unsigned>(i + 1),
      static_cast<unsigned>(config::kSpareCount));
  row(s, 2, "Now %s", en ? "enabled" : "disabled");
  row(s, 3, "C: %s", en ? "disable" : "enable");
  if (!en) return;
  const bool known = relay != 0 || (n.di_valid & input) != 0;
  const bool on    = relay != 0 ? (n.spare_relays & relay) != 0 : (n.di_levels & input) != 0;
  row(s, 5, "State %s", tri(known ? on : -1, "on", "off"));
}

void prompt_row(Screen* s, Page p, const View& v) {
  constexpr size_t r = kRows - 1;
  if (v.armed != Action::None) {
    row(s, r, "%s", prompt(v.armed));
    s->alert[r] = true;
    return;
  }
  const bool held  = v.snap != nullptr && v.snap->shutdown_held;
  const bool latch = v.snap != nullptr && v.snap->any_latch;
  row(s, r, "A>pg B:%s%s", held ? "on" : "off", latch                                          ? " C:clear"
      : p == Page::Reset || p == Page::Feature || p == Page::Spare ? " C:set"
                                                                   : "");
}

}  // namespace

const char* title(Page p) {
  switch (p) {
    case Page::Summary: return "summary";
    case Page::Pump:    return "pump";
    case Page::Alerts:  return "alerts";
    case Page::Network: return "network";
    case Page::Reset:   return "reset";
    case Page::Feature: return "feature";
    case Page::Spare:   return "spare";
    case Page::Count:   break;
  }
  return "";
}

void render(Page p, const View& v, Screen* out) {
  std::memset(out, 0, sizeof *out);
  switch (p) {
    case Page::Pump:    pump(out, v);       break;
    case Page::Alerts:  alert_list(out, v); break;
    case Page::Network: network(out, v);    break;
    case Page::Reset:   warm_reset(out, v); break;
    case Page::Feature: feature_page(out, v); break;
    case Page::Spare:   spare_page(out, v); break;
    default:            summary(out, v);    break;
  }
  prompt_row(out, p, v);
}

}  // namespace aqualink::ui

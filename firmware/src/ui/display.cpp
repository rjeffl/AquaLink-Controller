// SPDX-License-Identifier: MIT
//
// The panel's screens (FR-UI1 to FR-UI4). Tasks FW-08 and FW-28. Arduino-free.

#include "ui/display.h"

#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "logic/interlock.h"
#include "logic/lamp.h"
#include "sensors/temperature.h"

namespace aqualink::ui {

namespace {

using controller::Snapshot;
using interlock::Pending;
using interlock::Phase;
using interlock::UvState;
using interlock::ValveState;

constexpr int16_t kBarY = 113;  // the button row
constexpr int16_t kBarH = 22;

Block* add(Screen* s, int16_t x, int16_t y, int16_t w, int16_t h, Color bg, Color fg) {
  Block* b = &s->block[s->n < kMaxBlocks ? s->n++ : kMaxBlocks - 1];
  *b       = Block{};
  b->x     = x;
  b->y     = y;
  b->w     = w;
  b->h     = h;
  b->bg    = bg;
  b->fg    = fg;
  return b;
}

void text(Block* b, Font f, Align a, int16_t cy, const char* fmt, ...)
    __attribute__((format(printf, 5, 6)));
void text(Block* b, Font f, Align a, int16_t cy, const char* fmt, ...) {
  if (b->n >= kMaxLines) return;
  Line&   l = b->line[b->n++];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(l.s, sizeof l.s, fmt, ap);
  va_end(ap);
  l.font  = f;
  l.align = a;
  l.cy    = cy;
}

struct Str {
  char s[kLineCap];
};

// "3:12"
Str mmss(int32_t s) {
  Str o{};
  if (s < 0) s = 0;
  if (s > 5999) s = 5999;  // 99:59
  std::snprintf(o.s, sizeof o.s, "%ld:%02ld", static_cast<long>(s / 60), static_cast<long>(s % 60));
  return o;
}

Str psi(bool valid, float v) {
  Str o{};
  if (valid) {
    std::snprintf(o.s, sizeof o.s, "%.1f psi", static_cast<double>(v));
  } else {
    std::snprintf(o.s, sizeof o.s, "--");
  }
  return o;
}

const char* tri(int8_t v, const char* on, const char* off) { return v < 0 ? "--" : v ? on : off; }

bool has_pressure(const Snapshot& n) {
  return n.features[static_cast<size_t>(config::Feature::Pressure)] != config::FeatureMode::Off;
}
bool uv_latch(const Snapshot& n) { return n.uv.fault_latched || n.uv.sense_fault_latched; }
bool valve_latch(const Snapshot& n) {
  return n.valve.circuit_fault_latched || n.valve.branch_fault_latched ||
         n.system.interlock_latched;
}
bool is_safety(const alerts::AlertRecord& r) {
  return alerts::info(r.id).cls == alerts::AlertClass::Safety;
}
bool alert_active(const View& v, alerts::AlertId id, alerts::Severity* sev) {
  for (size_t i = 0; i < v.n_recs; ++i) {
    const alerts::AlertRecord& r = v.recs[i];
    if (r.id != id || !r.active || r.log_only) continue;
    *sev = r.severity;
    return true;
  }
  return false;
}

// --- the overview -------------------------------------------------------------------------

struct Banner {
  Color bg;
  Str   main;
  Str   sub;
};

Banner make(Color bg, const char* main, const char* sub = "") {
  Banner b{bg, {}, {}};
  std::snprintf(b.main.s, sizeof b.main.s, "%s", main);
  std::snprintf(b.sub.s, sizeof b.sub.s, "%s", sub);
  return b;
}
Banner waiting(const char* what, int32_t s, const char* sub = "") {
  Banner b = make(Color::Amber, what, sub);
  if (s >= 0) std::snprintf(b.main.s, sizeof b.main.s, "%.20s %.6s", what, mmss(s).s);
  return b;
}

// A state that isn't waiting: its color, or amber with the count while an alert is listed.
Banner settled(const Snapshot& n, Color bg, const char* what, const char* sub) {
  Banner b = make(bg, what, sub);
  if (n.alerts_shown == 0) return b;
  b.bg = Color::Amber;
  std::snprintf(b.main.s, sizeof b.main.s, "%.12s: %u alert%s", what,
                static_cast<unsigned>(n.alerts_shown), n.alerts_shown == 1 ? "" : "s");
  return b;
}

Banner fault_banner(const View& v) {
  const Snapshot& n = *v.snap;
  Banner          b = make(Color::Red, "FAULT");
  if (v.n_recs > 0) {
    const char* title = alerts::info(v.recs[0].id).title;
    std::snprintf(b.main.s, sizeof b.main.s, "%s", title);
    if (std::strlen(title) <= 14) {  // longer ones are easier to read, and fit, as written
      for (char* c = b.main.s; *c; ++c) *c = static_cast<char>(std::toupper(static_cast<unsigned char>(*c)));
    }
  }
  if (n.uv.pending == Pending::Off) {
    std::snprintf(b.sub.s, sizeof b.sub.s, "UV off in %.6s", mmss(n.uv.pending_s).s);
  } else if (n.alerts_shown > 1) {
    std::snprintf(b.sub.s, sizeof b.sub.s, "and %u more", static_cast<unsigned>(n.alerts_shown - 1));
  } else if (!n.any_latch) {
    std::snprintf(b.sub.s, sizeof b.sub.s, "Water is %s",
                  n.valve.state == ValveState::Open ? "on" : "off");
  }
  return b;
}

Banner state_banner(const View& v) {
  const Snapshot& n = *v.snap;
  if (n.rollup == alerts::Rollup::Fault) return fault_banner(v);
  if (n.restart_s >= 0) return waiting("RESTART IN", n.restart_s);
  if (!n.started) return make(Color::Amber, "STARTING");
  // Under what's off or going off (FR-A10).
  const char* lock = n.system.locked ? "Locked at the panel"
                     : v.lock_hint   ? "Plumbing work? Lock first"
                                     : "";
  switch (n.system.phase) {
    case Phase::MainsLoss: return make(Color::Amber, "MAINS OUT", "Water is off");
    case Phase::Testing:   return waiting("TESTING", n.system.phase_s, lock);
    case Phase::OffWait:   return waiting("UV OFF IN", n.system.phase_s, lock);
    case Phase::UvWait:    return waiting("UV ON IN", n.system.phase_s);
    case Phase::UvWarming:
      return n.system.phase_s >= 0 ? waiting("UV WARMING", n.system.phase_s)
                                   : make(Color::Amber, "UV NOT READY");
    case Phase::ValveWait: return waiting("OPENING IN", n.system.phase_s);
    case Phase::ValveClosed:
      if (n.valve.closed_reason == interlock::ClosedReason::BranchLost) {
        return make(Color::Amber, "NO VALVE POWER");
      }
      return settled(n, Color::Gray, "VALVE SHUT", lock);
    case Phase::On:
      if (n.valve.pending_close) return waiting("CLOSING IN", n.valve.pending_s, lock);
      if (n.valve.state != ValveState::Open) return make(Color::Amber, "OPENING");
      return settled(n, Color::Green, "WATER ON", v.remind          ? "Open the ball valve"
                                                     : n.system.locked ? lock
                                                                       : "");
    case Phase::Fault:  // the latch's alert is on its way to the list
      return make(Color::Red, "FAULT");
    case Phase::Off: break;
  }
  return settled(n, Color::Gray, "WATER OFF", lock);
}

Banner banner(const View& v) {
  Banner b = v.snap == nullptr ? make(Color::Amber, "STARTING") : state_banner(v);
  if (v.note != nullptr) {
    b = make(Color::Amber, "NOT DONE", v.note);
  } else if (v.sim) {
    std::snprintf(b.sub.s, sizeof b.sub.s, "SIMULATION: relays off");
  }
  return b;
}

Color on(Color bg) {
  return bg == Color::Red || bg == Color::Gray || bg == Color::Blue || bg == Color::Black
             ? Color::White
         : bg == Color::Dark ? Color::Dim
                             : Color::Black;
}

struct Look {
  Color       bg;
  const char* word;
};

Look uv_look(const Snapshot& n) {
  if (uv_latch(n)) return {Color::Red, "Fault"};
  if (n.uv.state == UvState::Ready) return {Color::Blue, "Ready"};
  if (n.uv.state == UvState::Warming) return {Color::Amber, "Warm"};
  if (n.uv.pending == Pending::On) return {Color::Amber, "Wait"};
  return {Color::Dark, "Off"};
}
Look valve_look(const Snapshot& n) {
  if (valve_latch(n)) return {Color::Red, "Fault"};
  if (n.valve.state == ValveState::Open) return {Color::Teal, "Open"};
  if (n.valve.relay) return {Color::Amber, "Wait"};
  return {Color::Dark, "Shut"};
}
Look pump_look(const Snapshot& n) {
  if (n.pump_on < 0) return {Color::Dark, "--"};
  return n.pump_on ? Look{Color::Green, "Run"} : Look{Color::Dark, "Idle"};
}

Block* tile(Screen* s, int i, const Look& k, Icon icon) {
  Block* b   = add(s, static_cast<int16_t>(3 + i * 59), 48, 57, 62, k.bg, on(k.bg));
  b->icon    = icon;
  b->icon_cy = 23;
  if (k.word[0] != '\0') text(b, Font::Small, Align::Center, 49, "%s", k.word);
  return b;
}

void pressure_tile(Screen* s, const View& v) {
  const Snapshot& n  = *v.snap;
  Color           bg = Color::Dark;
  alerts::Severity sev;
  if (alert_active(v, alerts::AlertId::PressureSensorP1, &sev) ||
      alert_active(v, alerts::AlertId::LowPressure, &sev)) {
    bg = sev == alerts::Severity::Alarm ? Color::Red : Color::Amber;
  }
  Block* b = tile(s, 3, Look{bg, ""}, Icon::None);
  if (bg == Color::Dark) b->fg = Color::White;
  if (has_pressure(n) && n.pressure.p[0].valid) {
    text(b, Font::Medium, Align::Center, 23, "%ld", std::lround(n.pressure.p[0].psi));
  } else {
    text(b, Font::Medium, Align::Center, 23, "--");
  }
  text(b, Font::Small, Align::Center, 49, "psi");
}

void overview(Screen* s, const View& v) {
  s->layout      = Layout::Overview;
  const Banner b = banner(v);
  Block*       h = add(s, 0, 0, kWidth, 44, b.bg, on(b.bg));
  if (b.sub.s[0] == '\0') {
    text(h, Font::Large, Align::Center, 22, "%s", b.main.s);
  } else {
    text(h, Font::Medium, Align::Center, 14, "%s", b.main.s);
    text(h, Font::Small, Align::Center, 33, "%s", b.sub.s);
  }
  if (v.snap == nullptr) return;
  h->lock = v.snap->system.locked;
  tile(s, 0, uv_look(*v.snap), Icon::Lamp);
  tile(s, 1, valve_look(*v.snap), Icon::Valve);
  tile(s, 2, pump_look(*v.snap), Icon::Pump);
  pressure_tile(s, v);
}

// --- info pages ---------------------------------------------------------------------------

void list_title(Screen* s, const View& v, const char* what) {
  s->layout = Layout::List;
  Block* b  = add(s, 0, 0, kWidth, 20, Color::Black, Color::White);
  b->lock   = v.snap != nullptr && v.snap->system.locked;
  text(b, Font::Small, Align::Center, 10, "%s%s", what, v.sim ? " (SIM)" : "");
}

constexpr uint8_t kRows = 5;

Block* row(Screen* s, uint8_t i, Color bg, Color fg, const char* left, const char* right,
           Font f = Font::Small) {
  Block* b = add(s, 0, static_cast<int16_t>(21 + i * 18), kWidth, 18, bg, fg);
  text(b, f, Align::Left, 8, "%s", left);
  if (right[0] != '\0') text(b, Font::Plain, Align::Right, 8, "%s", right);
  return b;
}

constexpr size_t  kReasonChars = 25;  // what fits across in Font::Plain
constexpr uint8_t kReasonRows  = 3;

// Copies one row's worth of words from `s` and returns the rest.
const char* wrap(const char* s, char (&out)[kLineCap]) {
  size_t n = std::strlen(s);
  if (n > kReasonChars) {
    n = kReasonChars;
    while (n > 0 && s[n] != ' ') --n;
    if (n == 0) n = kReasonChars;  // one long word
  }
  std::snprintf(out, sizeof out, "%.*s", static_cast<int>(n), s);
  s += n;
  while (*s == ' ') ++s;
  return s;
}

// The worst first. It gets its reason too, on up to three rows. Alarms are white on red and warnings amber; what's
// been acknowledged, or is only logged, is gray.
void alert_page(Screen* s, const View& v) {
  list_title(s, v, "ALERTS");
  if (v.alert_count == 0) {
    row(s, 0, Color::Black, Color::White, "No alerts", "");
    return;
  }
  uint8_t r     = 0;
  size_t  shown = 0;
  for (size_t i = 0; i < v.n_recs && r < kRows; ++i) {
    if (r == kRows - 1 && v.alert_count - i > 1) break;  // for "and N more"
    const alerts::AlertRecord& a     = v.recs[i];
    const bool                 quiet = a.acked || a.log_only;
    const bool                 red   = !quiet && a.severity == alerts::Severity::Alarm;
    row(s, r++, red ? Color::Red : Color::Black,
        red     ? Color::White
        : quiet ? Color::Dim
                : Color::Amber,
        alerts::info(a.id).title,
        a.log_only   ? "log"
        : a.acked    ? "seen"
        : !a.active  ? "over"
        : is_safety(a) ? "fault"
                       : "");
    ++shown;
    if (i == 0 && a.reason[0] != '\0') {
      char        part[kLineCap];
      const char* rest = a.reason;
      for (uint8_t l = 0; l < kReasonRows && *rest != '\0'; ++l) {
        rest = wrap(rest, part);
        row(s, r++, Color::Black, Color::White, part, "", Font::Plain);
      }
    }
  }
  if (shown < v.alert_count) {
    char more[kLineCap];
    std::snprintf(more, sizeof more, "and %u more", static_cast<unsigned>(v.alert_count - shown));
    row(s, kRows - 1, Color::Black, Color::Dim, more, "");
  }
}

const char* probe_fault(temperature::Fault f) {
  switch (f) {
    case temperature::Fault::Open:   return "probe open";
    case temperature::Fault::Short:  return "probe shorted";
    case temperature::Fault::Rail:           // these two mark all three, and have their own alerts
    case temperature::Fault::Modbus: return "no reading";
    case temperature::Fault::None:   break;
  }
  return "--";
}

void sensor_page(Screen* s, const View& v) {
  list_title(s, v, "SENSORS");
  if (v.snap == nullptr) return;
  const Snapshot& n = *v.snap;
  auto            r = [s](uint8_t i, const char* left, const char* right) {
    row(s, i, Color::Black, Color::White, left, right);
  };
  if (has_pressure(n)) {
    r(0, "Before filter", psi(n.pressure.p[0].valid, n.pressure.p[0].psi).s);
    r(1, "After filter", psi(n.pressure.p[1].valid, n.pressure.p[1].psi).s);
    r(2, "Filter drop", psi(n.pressure.dp_valid, n.pressure.dp).s);
  } else {
    r(0, "Before filter", "off");
    r(1, "After filter", "off");
    r(2, "Filter drop", "off");
  }
  char b[kLineCap];
  std::snprintf(b, sizeof b, "%s, mains %s", tri(n.pump_on, "on", "off"), tri(n.mains, "on", "off"));
  r(3, "Pump", b);
  std::snprintf(b, sizeof b, "%u h, %u days", static_cast<unsigned>(n.lamp.lamp_h_tenths / 10),
                static_cast<unsigned>(n.lamp.lamp_d));
  row(s, 4, Color::Black, n.lamp.status == lamp::Status::Ok ? Color::White : Color::Amber, "UV lamp",
      b);
}

// The three probes. Only a number is a reading: anything else is a word, or "--" while the 10 s
// average fills. No degree sign, because the panel's fonts are ASCII.
void temperature_page(Screen* s, const View& v) {
  list_title(s, v, "TEMPERATURE");
  if (v.snap == nullptr) return;
  const Snapshot& n   = *v.snap;
  const bool      off = n.features[static_cast<size_t>(config::Feature::Temperature)] ==
                   config::FeatureMode::Off;
  auto r = [&](uint8_t i, temperature::Probe p, const char* left) {
    const temperature::Reading& t   = n.temperature.p[static_cast<size_t>(p)];
    const bool                  bad = !off && t.fault != temperature::Fault::None;
    char                        b[kLineCap] = "--";
    if (off) {
      std::snprintf(b, sizeof b, "off");
    } else if (bad) {
      std::snprintf(b, sizeof b, "%s", probe_fault(t.fault));
    } else if (std::isfinite(t.f)) {
      std::snprintf(b, sizeof b, "%.1f F", static_cast<double>(t.f));
    }
    row(s, i, Color::Black, bad ? Color::Amber : Color::White, left, b);
  };
  r(0, temperature::Probe::Tank, "Tank");
  r(1, temperature::Probe::UvChamber, "UV chamber");
  r(2, temperature::Probe::PipeAir, "Pipe air");
}

void device_page(Screen* s, const View& v) {
  list_title(s, v, "DEVICE");
  auto r = [s](uint8_t i, const char* left, const char* right) {
    row(s, i, Color::Black, Color::White, left, right);
  };
  char b[kLineCap] = "starting";
  if (v.net != nullptr) {
    const NetView& n = *v.net;
    if (!n.configured) {
      std::snprintf(b, sizeof b, "not set");
    } else if (n.wifi_up) {
      std::snprintf(b, sizeof b, "%ld dBm", static_cast<long>(n.rssi_dbm));
    } else {
      std::snprintf(b, sizeof b, "down");
    }
    r(0, "WiFi", b);
    r(1, "Address", n.wifi_up ? n.ip : "--");
    r(2, "Home Assistant", n.mqtt_up ? "connected" : "down");
    std::snprintf(b, sizeof b, "%.31s", n.fw);
    r(3, "Build", b);
  } else {
    r(0, "WiFi", b);
  }
  if (v.snap != nullptr) {
    const uint32_t up = v.snap->mono_s;
    std::snprintf(b, sizeof b, "%ud %02u:%02u", static_cast<unsigned>(up / 86400),
                  static_cast<unsigned>(up / 3600 % 24), static_cast<unsigned>(up / 60 % 60));
    r(4, "Running for", b);
  }
}

// --- control and confirm ------------------------------------------------------------------

struct Face {
  Color       bg;
  Icon        icon;
  const char* title;
  const char* state;
};

Face face(Item i, const Snapshot& n) {
  const bool leaving = off_countdown(n);
  switch (i) {
    case Item::OffNow: return {Color::Amber, Icon::None, "Off now", "no test"};
    case Item::System:
      return leaving       ? Face{Color::Amber, Icon::None, "Water system", "turning OFF"}
             : n.system.on ? Face{n.system.phase == Phase::On ? Color::Green : Color::Amber,
                                  Icon::None, "Water system", "is ON"}
                           : Face{Color::Dark, Icon::None, "Water system", "is OFF"};
    case Item::Uv: {
      const Color bg = uv_look(n).bg;
      return {bg, Icon::Lamp, "UV", leaving ? "ending" : n.system.on ? "is ON" : "is OFF"};
    }
    case Item::Valve: {
      const Color bg = valve_look(n).bg;
      if (n.valve.pending_close) return {Color::Amber, Icon::Valve, "Valve", "closing"};
      if (n.valve.state == ValveState::Open) return {bg, Icon::Valve, "Valve", "is OPEN"};
      if (item_action(i, n) == Action::ValveClose) return {bg, Icon::Valve, "Valve", "waiting"};
      return {bg, Icon::Valve, "Valve", "is SHUT"};
    }
    case Item::Lock:
      return n.system.locked ? Face{Color::Amber, Icon::None, "Panel lock", "is ON"}
                             : Face{Color::Dark, Icon::None, "Panel lock", "is OFF"};
  }
  return {Color::Dark, Icon::None, "", ""};
}

void control(Screen* s, const View& v) {
  const Snapshot& n     = *v.snap;
  const Items     items = control_items(n);
  const uint8_t   tiles = items.n - 1;  // the lock has a row of its own below them
  s->layout             = tiles == 1   ? Layout::Control1
                          : tiles == 2 ? Layout::Control2
                                       : Layout::Control3;
  Block* t = add(s, 0, 0, kWidth, 20, Color::Black, Color::White);
  t->lock  = n.system.locked;
  text(t, Font::Small, Align::Center, 10, "CONTROL (%s)", config::wire(n.control_mode));
  constexpr int16_t kGap = 6;
  const int16_t     w    = static_cast<int16_t>((kWidth - 8 - kGap * (tiles - 1)) / tiles);
  for (uint8_t i = 0; i < tiles; ++i) {
    const Face k = face(items.item[i], n);
    Block* b = add(s, static_cast<int16_t>(4 + i * (w + kGap)), 21, w, 64, k.bg, on(k.bg));
    if (k.bg == Color::Dark) b->fg = Color::White;
    b->icon    = k.icon;
    b->icon_cy = 16;
    b->frame   = items.item[i] == v.selected;
    if (tiles == 1) {
      text(b, Font::Medium, Align::Center, 19, "%s", k.title);
      text(b, Font::Medium, Align::Center, 45, "%s", k.state);
    } else {
      text(b, Font::Small, Align::Center, k.icon == Icon::None ? 22 : 38, "%s", k.title);
      const char* state = k.state;
      if (tiles > 2 && std::strncmp(state, "is ", 3) == 0) state += 3;  // no room for it
      text(b, Font::Small, Align::Center, k.icon == Icon::None ? 42 : 53, "%s", state);
    }
  }
  const Face k = face(Item::Lock, n);
  Block*     b = add(s, 4, 88, kWidth - 8, 22, k.bg, k.bg == Color::Dark ? Color::White : on(k.bg));
  b->frame     = v.selected == Item::Lock;
  text(b, Font::Small, Align::Center, 11, "%s %s", k.title, k.state);
}

// The clear's own screen: what it will clear, by name.
void confirm_clear(Block* b, const View& v) {
  const Snapshot& n    = *v.snap;
  const unsigned  many = n.to_clear;
  size_t          seen = 0;
  for (size_t i = 0; i < v.n_recs && seen < 2; ++i) {
    const alerts::AlertRecord& r = v.recs[i];
    if (r.log_only || r.acked) continue;
    const char* t = alerts::info(r.id).title;
    if (seen == 0) {
      if (many > 1) {
        text(b, Font::Medium, Align::Center, 19, "Clear %u alerts?", many);
        text(b, Font::Small, Align::Center, 46, "%s", t);
      } else {
        text(b, Font::Medium, Align::Center, 19, "Clear this?");
        text(b, Font::Medium, Align::Center, 46, "%s", t);
      }
    } else if (many > 2) {
      text(b, Font::Small, Align::Center, 69, "and %u more", many - 1);
    } else {
      text(b, Font::Small, Align::Center, 69, "%s", t);
    }
    ++seen;
  }
  if (seen == 0) text(b, Font::Medium, Align::Center, 19, "Clear alerts?");
  // In `auto` an open valve is what the mode asks for, so it reopens. In `manual` a latch ended
  // the request.
  const bool reopens = n.system.on &&
                       n.valve.mode == interlock::ValveMode::Auto;
  text(b, Font::Small, Align::Center, 95, "%s",
       !n.any_latch ? "Marks as seen"
       : reopens    ? "Valve can open again"
                    : "Valve stays shut");
}

void confirm(Screen* s, const View& v) {
  const Snapshot& n = *v.snap;
  s->layout         = Layout::Confirm;
  Block* b          = add(s, 0, 0, kWidth, 112, Color::Amber, Color::Black);
  auto   lines      = [b](const char* title, const char* change, const char* third,
                   const char* last) {
    text(b, Font::Medium, Align::Center, 17, "%s", title);
    text(b, Font::Medium, Align::Center, 45, "%s", change);
    if (third[0] != '\0') text(b, Font::Medium, Align::Center, 73, "%s", third);
    text(b, Font::Small, Align::Center, 98, "%s", last);
  };
  constexpr const char* kBall = "Close ball valve first";
  switch (v.armed) {
    case Action::Clear: confirm_clear(b, v); break;
    case Action::SystemOn:
      lines("Turn WATER ON?", "OFF > ON", "", "UV first, then the valve");
      break;
    case Action::SystemOff:
      lines("Turn WATER OFF?", "ON > OFF", kBall,
            n.valve.relay ? "Then UV off, valve test" : "Then UV off");
      break;
    case Action::UvOn: lines("Turn UV ON?", "OFF > ON", "", "The valve doesn't move"); break;
    case Action::UvOff:
      lines("Turn UV OFF?", "ON > OFF", kBall,
            n.valve.relay ? "Main valve closes too" : "Main valve is shut");
      break;
    case Action::ValveOpen: lines("Open VALVE?", "SHUT > OPEN", "", "Opens when UV is ready"); break;
    case Action::ValveClose: lines("Close VALVE?", "OPEN > SHUT", "", "UV stays on"); break;
    case Action::OffNow: lines("Turn OFF NOW?", "No wait, no test", kBall, "UV and valve together"); break;
    // Locking isn't turning off, so say what's still on. The valve's relay says whether water can
    // flow: UV may be on with the valve shut, and off is still to come while it counts down.
    case Action::Lock: {
      constexpr const char* kAsk = "LOCK the panel?";
      constexpr const char* kHa  = "HA can't turn on";
      const bool leaving = off_countdown(n) || n.valve.pending_close;
      if (n.valve.relay && leaving) {
        lines(kAsk, kHa, "Water still ON", "Plumbing? Wait until it's off");
      } else if (n.valve.relay) {
        lines(kAsk, kHa, "Water stays ON", "For plumbing: turn it off first");
      } else if (n.system.on && n.valve.mode != interlock::ValveMode::Closed) {
        lines(kAsk, kHa, "Water can come ON", "For plumbing: turn it off first");
      } else if (n.system.on) {
        lines(kAsk, kHa, "UV stays ON", "Main valve is shut");
      } else {
        lines(kAsk, kHa, "", "HA can still turn off");
      }
      break;
    }
    case Action::Unlock: lines("UNLOCK?", "HA can turn on", "", "Nothing moves now"); break;
    case Action::None: break;
  }
}

// The bottom row: what each button does now.
void buttons(Screen* s, const View& v) {
  const char* label[3] = {"Info", "", ""};
  bool        hot      = false;
  if (v.armed != Action::None) {
    label[0] = "Cancel";
    label[2] = "Yes";
  } else if (v.snap == nullptr) {
    // A only.
  } else if (v.page == Page::Control) {
    label[0] = "Back";
    label[1] = control_items(*v.snap).n > 1 ? "Next" : "";
    label[2] = "Change";
  } else {
    label[0] = v.page == Page::Overview ? "Info" : "Next";
    label[1] = "Control";
    hot      = v.snap->to_clear > 0;
    label[2] = hot ? "Clear" : "";
  }
  for (int i = 0; i < 3; ++i) {
    const bool amber = i == 2 && hot;
    Block* b = add(s, static_cast<int16_t>(i * 80), kBarY, 80, kBarH,
                   amber ? Color::Amber : Color::Bar, amber ? Color::Black : Color::White);
    if (label[i][0] != '\0') text(b, Font::Small, Align::Center, 11, "%s", label[i]);
  }
}

}  // namespace

uint32_t rgb(Color c) {
  switch (c) {
    case Color::White: return 0xFFFFFF;
    case Color::Green: return 0x2FD05A;
    case Color::Amber: return 0xFFB800;
    case Color::Red:   return 0xE01B24;
    case Color::Gray:  return 0x777777;
    case Color::Dark:  return 0x2B2B2B;
    case Color::Dim:   return 0x9A9A9A;
    case Color::Blue:  return 0x2F7BFF;
    case Color::Teal:  return 0x17D4C0;
    case Color::Bar:   return 0x111111;
    case Color::Yellow: return 0xFFF000;
    case Color::Black: break;
  }
  return 0x000000;
}

bool same(const Block& a, const Block& b) {
  if (a.x != b.x || a.y != b.y || a.w != b.w || a.h != b.h || a.bg != b.bg || a.fg != b.fg ||
      a.icon != b.icon || a.icon_cy != b.icon_cy || a.frame != b.frame || a.lock != b.lock || a.n != b.n) {
    return false;
  }
  for (uint8_t i = 0; i < a.n; ++i) {
    const Line &p = a.line[i], &q = b.line[i];
    if (p.font != q.font || p.align != q.align || p.cy != q.cy || std::strcmp(p.s, q.s) != 0) {
      return false;
    }
  }
  return true;
}

Color banner_color(const View& v) { return banner(v).bg; }

void render(const View& v, Screen* out) {
  *out = Screen{};
  if (v.snap != nullptr && v.armed != Action::None) {
    confirm(out, v);
  } else if (v.snap != nullptr && v.page == Page::Control) {
    control(out, v);
  } else {
    switch (v.page) {
      case Page::Alerts:  alert_page(out, v);  break;
      case Page::Sensors: sensor_page(out, v); break;
      case Page::Temperature: temperature_page(out, v); break;
      case Page::Device:  device_page(out, v); break;
      default:            overview(out, v);    break;
    }
  }
  buttons(out, v);
}

}  // namespace aqualink::ui

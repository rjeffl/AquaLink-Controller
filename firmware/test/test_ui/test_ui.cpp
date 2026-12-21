// SPDX-License-Identifier: MIT
//
// FW-08: the panel's confirm guard, pages, forced alert page, buzzer, and page rendering.
// The clear is reachable only as C, then C again within 5 s, with a latch present.

#include <unity.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "logic/alerts.h"
#include "logic/controller.h"
#include "ui/buttons.h"
#include "ui/confirm.h"
#include "ui/display.h"

using namespace aqualink;
using alerts::Rollup;
using ui::Action;
using ui::Beep;
using ui::Button;
using ui::Page;
using ui::Panel;
using ui::PanelInputs;

void setUp() {}
void tearDown() {}

// --- confirm guard --------------------------------------------------------------------------

void test_clear_needs_c_twice_with_a_latch() {
  ui::ConfirmGuard g;
  TEST_ASSERT_EQUAL(Action::None, g.press(Button::C, 0, false, false));
  TEST_ASSERT_EQUAL(Action::None, g.armed());
  TEST_ASSERT_EQUAL(Action::None, g.press(Button::C, 100, false, true));
  TEST_ASSERT_EQUAL(Action::ClearLatches, g.armed());
  TEST_ASSERT_EQUAL(Action::ClearLatches, g.press(Button::C, 200, false, true));
  TEST_ASSERT_EQUAL(Action::None, g.armed());
}

void test_other_button_or_timeout_cancels() {
  ui::ConfirmGuard g;
  g.press(Button::C, 0, false, true);
  TEST_ASSERT_EQUAL(Action::None, g.press(Button::A, 100, false, true));
  TEST_ASSERT_EQUAL(Action::None, g.armed());

  g.press(Button::C, 1000, false, true);
  g.poll(1000 + ui::kConfirmWindowMs);
  TEST_ASSERT_EQUAL(Action::None, g.armed());
  // The late second press arms again rather than clearing.
  TEST_ASSERT_EQUAL(Action::None, g.press(Button::C, 1000 + ui::kConfirmWindowMs, false, true));
  TEST_ASSERT_EQUAL(Action::ClearLatches, g.armed());
}

void test_b_shuts_down_or_enables() {
  ui::ConfirmGuard g;
  g.press(Button::B, 0, false, false);
  TEST_ASSERT_EQUAL(Action::Shutdown, g.press(Button::B, 10, false, false));
  g.press(Button::B, 20, true, false);
  TEST_ASSERT_EQUAL(Action::Enable, g.press(Button::B, 30, true, false));
}

// --- pages and the forced alert page --------------------------------------------------------

PanelInputs in(Rollup r, uint32_t seq, bool buzzer = false) { return PanelInputs{r, seq, buzzer}; }

void test_a_pages_round() {
  Panel p;
  TEST_ASSERT_EQUAL(Page::Summary, p.page());
  p.press(Button::A, 0, false, false);
  TEST_ASSERT_EQUAL(Page::Pump, p.page());
  p.press(Button::A, 1, false, false);
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
  p.press(Button::A, 2, false, false);
  TEST_ASSERT_EQUAL(Page::Network, p.page());
  p.press(Button::A, 3, false, false);
  TEST_ASSERT_EQUAL(Page::Reset, p.page());
  for (size_t i = 0; i < config::kFeatureCount; ++i) {  // one page a feature
    p.press(Button::A, 4, false, false);
    TEST_ASSERT_EQUAL(Page::Feature, p.page());
    TEST_ASSERT_EQUAL(i, static_cast<size_t>(p.feature()));
  }
  for (size_t i = 0; i < config::kSpareCount; ++i) {  // and one a spare
    p.press(Button::A, 4, false, false);
    TEST_ASSERT_EQUAL(Page::Spare, p.page());
    TEST_ASSERT_EQUAL(i, static_cast<size_t>(p.spare()));
  }
  p.press(Button::A, 5, false, false);
  TEST_ASSERT_EQUAL(Page::Summary, p.page());
}

// FR-A9, FR-DI4: as for a feature.
void test_spare_enable_needs_its_page_and_c_twice() {
  Panel p;
  while (p.page() != Page::Spare) p.press(Button::A, 0, false, false);
  p.press(Button::A, 1, false, false);
  TEST_ASSERT_TRUE(p.spare() == config::Spare::Relay3);
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 100, false, false));
  TEST_ASSERT_EQUAL(Action::NextSpare, p.armed());
  TEST_ASSERT_EQUAL(Action::NextSpare, p.press(Button::C, 200, false, false));
  TEST_ASSERT_TRUE(p.spare() == config::Spare::Relay3);
  p.press(Button::C, 400, false, false);
  p.poll(450, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Action::None, p.armed());
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
}

// FR-C8: C twice on a feature's page. A fault that takes the screen drops what was armed, so C
// on the alert page can only mean clear.
void test_feature_setting_needs_its_page_and_c_twice() {
  Panel p;
  while (p.page() != Page::Feature) p.press(Button::A, 0, false, false);
  p.press(Button::A, 1, false, false);
  TEST_ASSERT_TRUE(p.feature() == config::Feature::Pump);
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 100, false, false));
  TEST_ASSERT_EQUAL(Action::NextFeature, p.armed());
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::A, 150, false, false));  // A cancels
  TEST_ASSERT_TRUE(p.feature() == config::Feature::Pump);                   // and doesn't page
  p.press(Button::C, 200, false, false);
  TEST_ASSERT_EQUAL(Action::NextFeature, p.press(Button::C, 300, false, false));

  p.press(Button::C, 400, false, false);
  p.poll(450, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
  TEST_ASSERT_EQUAL(Action::None, p.armed());
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 500, false, true));
  TEST_ASSERT_EQUAL(Action::ClearLatches, p.armed());
}


// FR-A8: C twice on the warm-reset page, and nowhere else. A latch keeps C for the clear.
void test_reset_setting_needs_its_page_and_c_twice() {
  Panel p;
  for (uint32_t t = 0; p.page() != Page::Reset; t += 10) {
    p.press(Button::C, t, false, false);
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    p.press(Button::A, t + 1, false, false);
  }
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 100, false, false));
  TEST_ASSERT_EQUAL(Action::NextReset, p.armed());
  TEST_ASSERT_EQUAL(Action::NextReset, p.press(Button::C, 200, false, false));
  p.press(Button::C, 300, false, true);
  TEST_ASSERT_EQUAL(Action::ClearLatches, p.armed());
  // A latch between the two presses doesn't turn the second into a clear.
  p.press(Button::A, 400, false, false);
  p.press(Button::C, 500, false, false);
  TEST_ASSERT_EQUAL(Action::NextReset, p.press(Button::C, 600, false, true));
}

void test_a_cancels_without_paging() {
  Panel p;
  p.press(Button::B, 0, false, false);
  TEST_ASSERT_EQUAL(Action::Shutdown, p.armed());
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::A, 100, false, false));
  TEST_ASSERT_EQUAL(Action::None, p.armed());
  TEST_ASSERT_EQUAL(Page::Summary, p.page());
}

void test_panel_clear_only_from_c_twice() {
  Panel p;
  // No sequence of A and B presses produces a clear.
  const Button seq[] = {Button::A, Button::B, Button::A, Button::B, Button::B, Button::A};
  uint32_t     t     = 0;
  for (Button b : seq) TEST_ASSERT_NOT_EQUAL(Action::ClearLatches, p.press(b, t += 100, false, true));
  p.press(Button::A, t += 100, false, true);  // cancel anything armed
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, t += 100, false, true));
  TEST_ASSERT_EQUAL(Action::ClearLatches, p.press(Button::C, t += 100, false, true));
}

void test_fault_forces_alert_page() {
  Panel p;
  p.poll(0, in(Rollup::Ok, 0));
  p.press(Button::A, 100, false, false);  // to Pump
  p.poll(200, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());

  // Paging away holds while the person is pressing...
  p.press(Button::A, 300, false, true);
  p.poll(400, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Page::Network, p.page());
  // ...until a new alert arrives,
  p.poll(500, in(Rollup::Fault, 2));
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
  // or the panel sits idle.
  p.press(Button::A, 600, false, true);
  p.poll(600 + ui::kIdleReturnMs - 1, in(Rollup::Fault, 2));
  TEST_ASSERT_EQUAL(Page::Network, p.page());
  p.poll(600 + ui::kIdleReturnMs, in(Rollup::Fault, 2));
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
}

void test_attention_does_not_force() {
  Panel p;
  p.press(Button::A, 0, false, false);
  p.poll(100, in(Rollup::Attention, 1));
  TEST_ASSERT_EQUAL(Page::Pump, p.page());
  p.poll(ui::kIdleReturnMs, in(Rollup::Attention, 1));
  TEST_ASSERT_EQUAL(Page::Summary, p.page());
}

void test_idle_counts_from_last_press() {
  Panel p;
  p.poll(0, in(Rollup::Fault, 1));
  p.press(Button::A, 1000, false, true);  // to Network
  p.press(Button::C, 2000, false, true);  // arms, and counts as a press
  p.poll(1000 + ui::kIdleReturnMs, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Page::Network, p.page());
  p.poll(2000 + ui::kIdleReturnMs, in(Rollup::Fault, 1));
  TEST_ASSERT_EQUAL(Action::None, p.armed());  // the guard's window ran out long ago
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
}

// --- buzzer ---------------------------------------------------------------------------------

void test_buzzer_off_by_default_setting() {
  Panel p;
  TEST_ASSERT_EQUAL(Beep::None, p.poll(0, in(Rollup::Fault, 1, false)));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(ui::kAlarmRepeatMs, in(Rollup::Fault, 1, false)));
  TEST_ASSERT_FALSE(p.alarming());
}

void test_alarm_repeats_until_press() {
  Panel p;
  // A boot with a stored latch: the registry's first notify.
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(0, in(Rollup::Fault, 1, true)));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(ui::kAlarmRepeatMs - 1, in(Rollup::Fault, 1, true)));
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(ui::kAlarmRepeatMs, in(Rollup::Fault, 1, true)));
  p.press(Button::A, ui::kAlarmRepeatMs + 1, false, true);
  TEST_ASSERT_EQUAL(Beep::None, p.poll(3 * ui::kAlarmRepeatMs, in(Rollup::Fault, 1, true)));
  // A new alert starts it again.
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(3 * ui::kAlarmRepeatMs + 1, in(Rollup::Fault, 2, true)));
}

void test_alarm_stops_when_fault_clears() {
  Panel p;
  p.poll(0, in(Rollup::Fault, 1, true));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(ui::kAlarmRepeatMs, in(Rollup::Ok, 1, true)));
  TEST_ASSERT_FALSE(p.alarming());
}

void test_attention_chirps_once() {
  Panel p;
  p.poll(0, in(Rollup::Ok, 0, true));
  TEST_ASSERT_EQUAL(Beep::Chirp, p.poll(100, in(Rollup::Attention, 1, true)));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(100 + ui::kAlarmRepeatMs, in(Rollup::Attention, 1, true)));
}

// --- rendering ------------------------------------------------------------------------------

controller::Snapshot snap_ok() {
  controller::Snapshot s{};
  s.valve.pending_s = -1;
  s.restart_s       = -1;
  s.started      = true;
  s.rollup       = Rollup::Ok;
  s.uv.state     = interlock::UvState::Ready;
  s.valve.state  = interlock::ValveState::Open;
  s.pump_on      = 1;
  s.mains        = -1;
  s.control_mode = config::ControlMode::Auto;
  s.lamp.lamp_h_tenths = 12345;
  s.lamp.lamp_d  = 30;
  s.mono_s       = 2 * 86400 + 3 * 3600 + 4 * 60;
  return s;
}

ui::View view(const controller::Snapshot* s) {
  ui::View v{};
  v.snap  = s;
  v.armed = Action::None;
  return v;
}

void assert_fits(const ui::Screen& sc) {
  for (size_t r = 0; r < ui::kRows; ++r) TEST_ASSERT_LESS_OR_EQUAL(ui::kCols, std::strlen(sc.line[r]));
}

void test_summary_page() {
  const controller::Snapshot s = snap_ok();
  ui::Screen sc;
  ui::render(Page::Summary, view(&s), &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("AquaLink OK", sc.line[0]);
  TEST_ASSERT_EQUAL_STRING("UV ready", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("Valve open", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("Pump on", sc.line[3]);
  TEST_ASSERT_EQUAL_STRING("Pressure: no sensor", sc.line[4]);
  TEST_ASSERT_EQUAL_STRING("Mode auto", sc.line[5]);
  TEST_ASSERT_EQUAL_STRING("A>pg B:off", sc.line[ui::kRows - 1]);
  TEST_ASSERT_FALSE(sc.alert[0]);
}

void test_summary_latched_and_shutdown() {
  controller::Snapshot s = snap_ok();
  s.rollup             = Rollup::Fault;
  s.uv.state           = interlock::UvState::Fault;
  s.uv.fault_latched   = true;
  s.valve.state        = interlock::ValveState::Closed;
  s.any_latch          = true;
  s.shutdown_held      = true;
  ui::View v           = view(&s);
  v.sim                = true;
  ui::Screen sc;
  ui::render(Page::Summary, v, &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("AquaLink SIM FAULT", sc.line[0]);
  TEST_ASSERT_TRUE(sc.alert[0]);
  TEST_ASSERT_EQUAL_STRING("UV fault LATCH", sc.line[1]);
  TEST_ASSERT_TRUE(sc.alert[1]);
  TEST_ASSERT_EQUAL_STRING("SHUTDOWN (panel)", sc.line[6]);
  TEST_ASSERT_EQUAL_STRING("A>pg B:on C:clear", sc.line[ui::kRows - 1]);
}

void test_armed_prompt_row() {
  const controller::Snapshot s = snap_ok();
  ui::View v = view(&s);
  v.armed    = Action::ClearLatches;
  ui::Screen sc;
  ui::render(Page::Alerts, v, &sc);
  TEST_ASSERT_EQUAL_STRING("C again: clear", sc.line[ui::kRows - 1]);
  TEST_ASSERT_TRUE(sc.alert[ui::kRows - 1]);
  for (Action a : {Action::ClearLatches, Action::Shutdown, Action::Enable, Action::NextReset}) {
    TEST_ASSERT_LESS_OR_EQUAL(ui::kCols, std::strlen(ui::prompt(a)));
  }
}

void test_before_first_snapshot() {
  ui::Screen sc;
  for (uint8_t p = 0; p < ui::kPageCount; ++p) {
    ui::render(static_cast<Page>(p), view(nullptr), &sc);
    assert_fits(sc);
  }
  ui::render(Page::Summary, view(nullptr), &sc);
  TEST_ASSERT_EQUAL_STRING("AquaLink", sc.line[0]);
  TEST_ASSERT_EQUAL_STRING("Starting", sc.line[2]);
}

alerts::AlertRecord rec(alerts::AlertId id, alerts::Severity sev, const char* reason) {
  alerts::AlertRecord r{};
  r.id       = id;
  r.severity = sev;
  r.active   = true;
  std::snprintf(r.reason, sizeof r.reason, "%s", reason);
  return r;
}

void test_alerts_page() {
  controller::Snapshot s = snap_ok();
  s.rollup = Rollup::Fault;
  const alerts::AlertRecord recs[] = {
      rec(alerts::AlertId::UvFault, alerts::Severity::Alarm, "not ready after warm-up"),
      rec(alerts::AlertId::LampAge, alerts::Severity::Warning, "11 months"),
  };
  ui::View v    = view(&s);
  v.recs        = recs;
  v.n_recs      = 2;
  v.alert_count = 2;
  ui::Screen sc;
  ui::render(Page::Alerts, v, &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("Alerts FAULT", sc.line[0]);
  TEST_ASSERT_EQUAL_STRING("!UV fault", sc.line[1]);
  TEST_ASSERT_TRUE(sc.alert[1]);
  TEST_ASSERT_EQUAL_STRING(" not ready after wa", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("*UV lamp age", sc.line[3]);
  TEST_ASSERT_FALSE(sc.alert[3]);
  TEST_ASSERT_EQUAL_STRING("", sc.line[4]);
}

void test_alerts_page_overflow() {
  const controller::Snapshot s = snap_ok();
  alerts::AlertRecord recs[8];
  for (size_t i = 0; i < 8; ++i) {
    recs[i] = rec(static_cast<alerts::AlertId>(i), alerts::Severity::Warning, "");
  }
  ui::View v    = view(&s);
  v.recs        = recs;
  v.n_recs      = 8;
  v.alert_count = 10;
  ui::Screen sc;
  ui::render(Page::Alerts, v, &sc);
  assert_fits(sc);
  // Rows 1-5 list five; row 6 counts the rest.
  TEST_ASSERT_EQUAL_STRING("+5 more", sc.line[ui::kRows - 2]);

  // Exactly as many as fit: no "+N more".
  v.n_recs = v.alert_count = 6;
  ui::render(Page::Alerts, v, &sc);
  TEST_ASSERT_EQUAL('*', sc.line[ui::kRows - 2][0]);

  v.n_recs = v.alert_count = 0;
  ui::render(Page::Alerts, v, &sc);
  TEST_ASSERT_EQUAL_STRING("No alerts", sc.line[1]);
}

void test_network_page() {
  const controller::Snapshot s = snap_ok();
  ui::NetView n{};
  n.configured = true;
  n.wifi_up    = true;
  n.rssi_dbm   = -67;
  std::snprintf(n.ip, sizeof n.ip, "192.168.1.50");
  n.mqtt_up = false;
  std::snprintf(n.device_id, sizeof n.device_id, "aqualink-well");
  std::snprintf(n.fw, sizeof n.fw, "0.1.0+g1a2b3c4");
  ui::View v = view(&s);
  v.net      = &n;
  ui::Screen sc;
  ui::render(Page::Network, v, &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("WiFi up -67 dBm", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("192.168.1.50", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("MQTT down", sc.line[3]);
  TEST_ASSERT_EQUAL_STRING("aqualink-well", sc.line[4]);
  TEST_ASSERT_EQUAL_STRING("Up 2d 03:04", sc.line[6]);

  n.configured = false;
  n.wifi_up    = false;
  ui::render(Page::Network, v, &sc);
  TEST_ASSERT_EQUAL_STRING("WiFi not set", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("", sc.line[2]);
}

void test_pump_page() {
  const controller::Snapshot s = snap_ok();
  ui::Screen sc;
  ui::render(Page::Pump, view(&s), &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("Pump on", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("Mains --", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("Tank: no sensor", sc.line[3]);
  TEST_ASSERT_EQUAL_STRING("Lamp 1234.5 h", sc.line[4]);
}

// FW-12: the rows only change while `pressure` measures, and the widest readings fit.
void test_pressures_on_the_panel() {
  controller::Snapshot s = snap_ok();
  s.features[0]          = config::FeatureMode::Observe;
  s.pressure.p[0].valid  = true;
  s.pressure.p[0].psi    = 52.34f;
  ui::Screen sc;
  ui::render(Page::Summary, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("P1 52.3 P2 --", sc.line[4]);
  ui::render(Page::Pump, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("Tank 52.3 dP --", sc.line[3]);
  s.pressure.p[1].valid = s.pressure.dp_valid = true;
  s.pressure.p[0].psi = s.pressure.p[1].psi = 100.0f;
  s.pressure.dp       = -10.0f;
  ui::render(Page::Summary, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("P1 100.0 P2 100.0", sc.line[4]);
  ui::render(Page::Pump, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("Tank 100.0 dP -10.0", sc.line[3]);
  s.features[0] = config::FeatureMode::Off;
  ui::render(Page::Summary, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("Pressure: no sensor", sc.line[4]);
}

// FR-V10: the time left on a held close, UV-off or restart. The longest must fit the row.
void test_summary_shows_held_changes() {
  controller::Snapshot s = snap_ok();
  s.valve.pending_close = true;
  s.valve.pending_s     = 600;
  s.uv.pending          = interlock::Pending::Off;
  s.uv.pending_s        = 3600;
  s.restart_s           = 45;
  ui::Screen sc;
  ui::render(ui::Page::Summary, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("UV off in 3600s", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("Valve close in 600s", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("Restart in 45s", sc.line[6]);
  s.valve.circuit_fault_latched = true;  // a latch takes the row back
  ui::render(ui::Page::Summary, view(&s), &sc);
  TEST_ASSERT_NOT_NULL(std::strstr(sc.line[2], "LATCH"));
}

void test_reset_page() {
  controller::Snapshot s = snap_ok();
  s.reset = {config::UvReset::Hold, config::ValveReset::Reopen, warm::UvDid::Held,
             warm::ValveDid::Reopening, warm::Reason::NotValidated};
  ui::Screen sc;
  ui::render(Page::Reset, view(&s), &sc);
  assert_fits(sc);
  TEST_ASSERT_EQUAL_STRING("UV hold", sc.line[1]);
  TEST_ASSERT_EQUAL_STRING("Valve reopen", sc.line[2]);
  TEST_ASSERT_EQUAL_STRING("C: UV hold", sc.line[3]);
  TEST_ASSERT_EQUAL_STRING("   valve hold", sc.line[4]);
  TEST_ASSERT_EQUAL_STRING("Was held/reopening", sc.line[5]);
  TEST_ASSERT_EQUAL_STRING("not_validated", sc.line[6]);
  TEST_ASSERT_EQUAL_STRING("A>pg B:off C:set", sc.line[ui::kRows - 1]);
  s.any_latch = true;
  ui::render(Page::Reset, view(&s), &sc);
  TEST_ASSERT_EQUAL_STRING("A>pg B:off C:clear", sc.line[ui::kRows - 1]);
}

void test_feature_page() {
  controller::Snapshot s = snap_ok();
  s.features[2]          = config::FeatureMode::Observe;
  ui::Screen sc;
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    ui::View v = view(&s);
    v.feature  = static_cast<config::Feature>(i);
    ui::render(Page::Feature, v, &sc);
    assert_fits(sc);
    if (i != 2) {
      TEST_ASSERT_EQUAL_STRING("Now off", sc.line[2]);
      TEST_ASSERT_EQUAL_STRING("C: observe", sc.line[3]);
      TEST_ASSERT_EQUAL_STRING("", sc.line[5]);
      continue;
    }
    TEST_ASSERT_EQUAL_STRING("mains 3/5", sc.line[1]);
    TEST_ASSERT_EQUAL_STRING("Now observe", sc.line[2]);
    TEST_ASSERT_EQUAL_STRING("C: on", sc.line[3]);
    TEST_ASSERT_EQUAL_STRING("On: water shuts off", sc.line[5]);
    TEST_ASSERT_EQUAL_STRING("A>pg B:off C:set", sc.line[ui::kRows - 1]);
  }
}

void test_spare_page() {
  controller::Snapshot s = snap_ok();
  s.spare_enabled[2]     = true;
  s.spare_relays         = 0x08;
  ui::Screen sc;
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    ui::View v = view(&s);
    v.spare    = static_cast<config::Spare>(i);
    ui::render(Page::Spare, v, &sc);
    assert_fits(sc);
    TEST_ASSERT_EQUAL_STRING(i == 2 ? "Now enabled" : "Now disabled", sc.line[2]);
    TEST_ASSERT_EQUAL_STRING(i == 2 ? "C: disable" : "C: enable", sc.line[3]);
    TEST_ASSERT_EQUAL_STRING(i == 2 ? "State on" : "", sc.line[5]);
    if (i == 2) TEST_ASSERT_EQUAL_STRING("relay4 3/6", sc.line[1]);
    TEST_ASSERT_EQUAL_STRING("A>pg B:off C:set", sc.line[ui::kRows - 1]);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_clear_needs_c_twice_with_a_latch);
  RUN_TEST(test_other_button_or_timeout_cancels);
  RUN_TEST(test_b_shuts_down_or_enables);
  RUN_TEST(test_a_pages_round);
  RUN_TEST(test_reset_setting_needs_its_page_and_c_twice);
  RUN_TEST(test_reset_page);
  RUN_TEST(test_feature_setting_needs_its_page_and_c_twice);
  RUN_TEST(test_feature_page);
  RUN_TEST(test_spare_page);
  RUN_TEST(test_spare_enable_needs_its_page_and_c_twice);
  RUN_TEST(test_a_cancels_without_paging);
  RUN_TEST(test_panel_clear_only_from_c_twice);
  RUN_TEST(test_fault_forces_alert_page);
  RUN_TEST(test_attention_does_not_force);
  RUN_TEST(test_idle_counts_from_last_press);
  RUN_TEST(test_buzzer_off_by_default_setting);
  RUN_TEST(test_alarm_repeats_until_press);
  RUN_TEST(test_alarm_stops_when_fault_clears);
  RUN_TEST(test_attention_chirps_once);
  RUN_TEST(test_summary_page);
  RUN_TEST(test_summary_latched_and_shutdown);
  RUN_TEST(test_armed_prompt_row);
  RUN_TEST(test_before_first_snapshot);
  RUN_TEST(test_alerts_page);
  RUN_TEST(test_alerts_page_overflow);
  RUN_TEST(test_network_page);
  RUN_TEST(test_pump_page);
  RUN_TEST(test_summary_shows_held_changes);
  RUN_TEST(test_pressures_on_the_panel);
  return UNITY_END();
}

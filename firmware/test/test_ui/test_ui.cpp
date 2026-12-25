// SPDX-License-Identifier: MIT
//
// FW-08 and FW-28: the panel. Buttons and pages, the confirm guard, the return to the overview, the
// buzzer, what each screen says, and what gets drawn. Then the panel on the whole model:
// presses go through ui::perform() to the relays, as in the logic task.

#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/interlock.h"
#include "logic/sim_plant.h"
#include "storage/nvs_store.h"
#include "ui/buttons.h"
#include "ui/display.h"
#include "ui/paint.h"

using namespace aqualink;
using alerts::AlertId;
using alerts::Rollup;
using alerts::Severity;
using config::ControlMode;
using controller::Snapshot;
using interlock::Phase;
using interlock::UvState;
using interlock::ValveMode;
using interlock::ValveState;
using ui::Action;
using ui::Beep;
using ui::Button;
using ui::Color;
using ui::Ink;
using ui::Item;
using ui::Page;
using ui::Panel;
using ui::Screen;
using ui::View;

void setUp() {}
void tearDown() {}

namespace {

Snapshot water_on(ControlMode m = ControlMode::Manual) {
  Snapshot s{};
  s.started         = true;
  s.rollup          = Rollup::Ok;
  s.control_mode    = m;
  s.uv.state        = UvState::Ready;
  s.uv.power        = true;
  s.uv.pending_s    = -1;
  s.valve.state     = ValveState::Open;
  s.valve.relay     = true;
  s.valve.mode      = m == ControlMode::Auto ? ValveMode::Auto : ValveMode::OpenRequest;
  s.valve.pending_s = -1;
  s.system.on       = true;
  s.system.phase    = Phase::On;
  s.system.phase_s  = -1;
  s.restart_s       = -1;
  s.mains           = 1;
  s.pump_on         = 0;
  return s;
}

Snapshot water_off(ControlMode m = ControlMode::Manual) {
  Snapshot s     = water_on(m);
  s.uv.state     = UvState::Off;
  s.uv.power     = false;
  s.valve.state  = ValveState::Closed;
  s.valve.relay  = false;
  s.valve.mode   = m == ControlMode::Auto ? ValveMode::Auto : ValveMode::Closed;
  s.system.on    = false;
  s.system.phase = Phase::Off;
  return s;
}

Snapshot counting_down(ControlMode m = ControlMode::Manual, int32_t left = 520) {
  Snapshot s            = water_on(m);
  s.system.on           = false;
  s.uv.pending          = interlock::Pending::Off;
  s.uv.pending_s        = left;
  s.valve.pending_close = m == ControlMode::Auto;
  s.system.phase        = Phase::OffWait;
  s.system.phase_s      = left;
  return s;
}

Snapshot with_latch(Snapshot s, uint32_t seq) {
  s.rollup           = Rollup::Fault;
  s.any_latch        = true;
  s.uv.fault_latched = true;
  s.uv.state         = UvState::Fault;
  s.system.phase     = Phase::Fault;
  s.notify_seq       = seq;
  s.alerts_shown = s.to_clear = 1;
  return s;
}

Snapshot with_warning(Snapshot s, uint32_t seq) {
  s.rollup     = Rollup::Attention;
  s.notify_seq = seq;
  s.alerts_shown = s.to_clear = 1;
  return s;
}

alerts::AlertRecord rec(AlertId id, Severity sev, const char* reason) {
  alerts::AlertRecord r{};
  r.id       = id;
  r.severity = sev;
  r.active   = true;
  std::snprintf(r.reason, sizeof r.reason, "%s", reason);
  return r;
}

View of(const Snapshot& s) {
  View v;
  v.snap = &s;
  return v;
}

Screen shot(const View& v) {
  Screen sc;
  ui::render(v, &sc);
  return sc;
}

bool shows(const Screen& sc, const char* text) {
  for (uint8_t b = 0; b < sc.n; ++b) {
    for (uint8_t l = 0; l < sc.block[b].n; ++l) {
      if (std::strcmp(sc.block[b].line[l].s, text) == 0) return true;
    }
  }
  return false;
}
#define SHOWS(sc, text) TEST_ASSERT_TRUE_MESSAGE(shows(sc, text), text)

const char* banner(const Screen& sc) { return sc.block[0].line[0].s; }
const char* banner_sub(const Screen& sc) { return sc.block[0].n > 1 ? sc.block[0].line[1].s : ""; }
// The label over a button.
const char* label(const Screen& sc, Button b) {
  const ui::Block& k = sc.block[sc.n - 3 + static_cast<int>(b)];
  return k.n > 0 ? k.line[0].s : "";
}

}  // namespace

// --- buttons and pages ----------------------------------------------------------------------

void test_a_steps_through_the_info_pages() {
  Panel          p;
  const Snapshot s = water_on();
  for (Page want : {Page::Alerts, Page::Sensors, Page::Temperature, Page::Device, Page::Overview}) {
    TEST_ASSERT_EQUAL(Action::None, p.press(Button::A, 0, &s));
    TEST_ASSERT_EQUAL(want, p.page());
  }
}

void test_b_opens_control_from_any_page_and_a_goes_back() {
  const Snapshot s = water_on();
  for (int pages = 0; pages < ui::kInfoPages; ++pages) {
    Panel p;
    for (int i = 0; i < pages; ++i) p.press(Button::A, 0, &s);
    p.press(Button::B, 0, &s);
    TEST_ASSERT_EQUAL(Page::Control, p.page());
    p.press(Button::A, 0, &s);
    TEST_ASSERT_EQUAL(Page::Overview, p.page());
  }
}

void test_before_logic_runs_only_a_works() {
  Panel p;
  for (Button b : {Button::B, Button::C, Button::C}) {
    TEST_ASSERT_EQUAL(Action::None, p.press(b, 0, nullptr));
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    TEST_ASSERT_EQUAL(Page::Overview, p.page());
  }
  p.press(Button::A, 0, nullptr);
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
  TEST_ASSERT_EQUAL(Beep::None, p.poll(0, nullptr));
}

void test_c_does_nothing_with_nothing_to_clear() {
  Panel          p;
  const Snapshot s = water_on();
  for (int i = 0; i < 8; ++i) {
    TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 0, &s));
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    p.press(Button::A, 0, &s);
  }
}

// Done-when: C clears a latched fault from any page.
void test_c_twice_clears_from_every_page() {
  const Snapshot s = with_latch(water_off(), 1);
  for (int pages = 0; pages < ui::kInfoPages; ++pages) {
    Panel p;
    p.poll(0, &s);
    for (int i = 0; i < pages; ++i) p.press(Button::A, 0, &s);
    TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 10, &s));
    TEST_ASSERT_EQUAL(Action::Clear, p.armed());
    TEST_ASSERT_EQUAL(Action::Clear, p.press(Button::C, 20, &s));
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    TEST_ASSERT_EQUAL(Page::Overview, p.page());
  }
}

void test_confirm_cancels_on_a_b_or_time() {
  const Snapshot s = with_latch(water_off(), 1);
  Panel          p;
  p.poll(0, &s);
  for (Button b : {Button::A, Button::B}) {
    p.press(Button::C, 0, &s);
    TEST_ASSERT_EQUAL(Action::None, p.press(b, 10, &s));
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    TEST_ASSERT_EQUAL(Page::Overview, p.page());  // and the button did nothing else
  }
  p.press(Button::C, 1000, &s);
  p.poll(1000 + ui::kConfirmWindowMs - 1, &s);
  TEST_ASSERT_EQUAL(Action::Clear, p.armed());
  // Late: it asks again, and doesn't clear, even if no poll came between.
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 1000 + ui::kConfirmWindowMs, &s));
  TEST_ASSERT_EQUAL(Action::Clear, p.armed());
}

void test_control_items_by_mode() {
  auto check = [](const Snapshot& s, std::vector<Item> want) {
    const ui::Items it = ui::control_items(s);
    want.push_back(Item::Lock);  // always there, and last
    TEST_ASSERT_EQUAL(want.size(), it.n);
    for (size_t i = 0; i < want.size(); ++i) TEST_ASSERT_EQUAL(want[i], it.item[i]);
  };
  check(water_on(), {Item::Uv, Item::Valve});
  check(water_off(), {Item::Uv, Item::Valve});
  check(counting_down(), {Item::OffNow, Item::Uv, Item::Valve});
  check(water_on(ControlMode::Auto), {Item::System});
  check(water_off(ControlMode::Auto), {Item::System});
  check(counting_down(ControlMode::Auto), {Item::OffNow, Item::System});
  Snapshot testing     = water_off(ControlMode::Auto);
  testing.system.phase = Phase::Testing;
  check(testing, {Item::OffNow, Item::System});
  // UV on and the valve closed by itself, from HA or here.
  Snapshot shut   = water_on(ControlMode::Auto);
  shut.valve.mode = ValveMode::Closed;
  shut.valve.relay = false;
  check(shut, {Item::System, Item::Valve});
  TEST_ASSERT_EQUAL(Action::ValveOpen, ui::item_action(Item::Valve, shut));
  // The lock changes nothing else.
  shut.system.locked = true;
  check(shut, {Item::System, Item::Valve});
  TEST_ASSERT_EQUAL(Action::ValveOpen, ui::item_action(Item::Valve, shut));
  TEST_ASSERT_EQUAL(Action::Unlock, ui::item_action(Item::Lock, shut));
  shut.system.locked = false;
  TEST_ASSERT_EQUAL(Action::Lock, ui::item_action(Item::Lock, shut));
  // The most there can be: turned on again during the test.
  testing.system.on           = true;
  testing.valve.relay         = true;
  testing.valve.pending_close = true;
  check(testing, {Item::OffNow, Item::System, Item::Valve});
}

// FR-A10: the reminder to lock, after an off or a close here.
void test_lock_hint() {
  const Snapshot on = water_on(), off = water_off(), wait = counting_down();
  for (Item it : {Item::Uv, Item::Valve}) {
    Panel p;
    p.press(Button::B, 0, &on);
    if (it == Item::Valve) p.press(Button::B, 1, &on);
    p.press(Button::C, 2, &on);
    TEST_ASSERT_FALSE(p.lockHint());
    p.press(Button::C, 3, &on);
    p.poll(4, &on);  // logic hasn't acted yet
    TEST_ASSERT_TRUE(p.lockHint());
  }
  Panel p;
  p.press(Button::B, 0, &on);
  p.press(Button::C, 1, &on);
  p.press(Button::C, 2, &on);
  uint32_t t = 3;  // a countdown longer than the hint
  for (; t < 3 * ui::kRemindMs; t += 1000) p.poll(t, &wait);
  TEST_ASSERT_TRUE(p.lockHint());
  View v = of(wait);
  v.lock_hint = true;
  TEST_ASSERT_EQUAL_STRING("Plumbing work? Lock first", banner_sub(shot(v)));
  v = of(off);
  v.lock_hint = true;
  TEST_ASSERT_EQUAL_STRING("Plumbing work? Lock first", banner_sub(shot(v)));
  v = of(on);  // HA turned it on: nothing to say
  v.lock_hint = true;
  TEST_ASSERT_EQUAL_STRING("", banner_sub(shot(v)));
  p.poll(t, &off);
  TEST_ASSERT_TRUE(p.lockHint());
  Snapshot locked      = off;
  locked.system.locked = true;
  p.poll(t + 1, &locked);
  TEST_ASSERT_FALSE(p.lockHint());
  // It ends by itself too.
  p.press(Button::B, t + 2, &on);
  p.press(Button::C, t + 3, &on);
  p.press(Button::C, t + 4, &on);
  p.poll(t + 5, &off);
  TEST_ASSERT_TRUE(p.lockHint());
  p.poll(t + 4 + ui::kRemindMs, &off);
  TEST_ASSERT_FALSE(p.lockHint());
}

// A padlock on every page while locked, and nowhere otherwise.
void test_lock_shows_on_every_page() {
  for (bool lock : {false, true}) {
    for (Snapshot s : {water_on(), water_off(), counting_down(), with_latch(water_off(), 1)}) {
      s.system.locked = lock;
      View v          = of(s);
      for (Page p : {Page::Overview, Page::Alerts, Page::Sensors, Page::Temperature, Page::Device, Page::Control}) {
        v.page = p;
        TEST_ASSERT_EQUAL(lock, shot(v).block[0].lock);
      }
      SHOWS(shot(v), lock ? "Panel lock is ON" : "Panel lock is OFF");
    }
  }
  // Locking with water on says that it stays on.
  Snapshot s = water_on();
  View     v = of(s);
  v.armed    = Action::Lock;
  SHOWS(shot(v), "Water stays ON");
  s = water_off();
  TEST_ASSERT_FALSE(shows(shot(v), "Water stays ON"));
}

// The Lock screen goes by the valve's relay and the countdown, not by whether UV is wanted.
void test_lock_says_whether_water_can_flow() {
  auto expect = [](Snapshot s, const char* third, const char* last) {
    View v  = of(s);
    v.armed = Action::Lock;
    const Screen sc = shot(v);
    SHOWS(sc, last);
    for (const char* t : {"Water stays ON", "Water still ON", "Water can come ON", "UV stays ON"}) {
      TEST_ASSERT_EQUAL_MESSAGE(std::strcmp(t, third) == 0, shows(sc, t), t);
    }
  };
  for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
    expect(water_on(m), "Water stays ON", "For plumbing: turn it off first");
    expect(water_off(m), "", "HA can still turn off");
    // UV OFF IN: off is asked for, and water still flows.
    expect(counting_down(m), "Water still ON", "Plumbing? Wait until it's off");
    Snapshot testing         = counting_down(m, 5);  // UV is off and Relay 1 still on
    testing.uv.power         = false;
    testing.uv.pending       = interlock::Pending::None;
    testing.system.phase     = Phase::Testing;
    testing.valve.pending_close = true;
    expect(testing, "Water still ON", "Plumbing? Wait until it's off");
    // Only the valve is closing.
    Snapshot closing            = water_on(m);
    closing.valve.pending_close = true;
    closing.valve.mode          = ValveMode::Closed;
    expect(closing, "Water still ON", "Plumbing? Wait until it's off");
    // UV on, valve shut by a command.
    Snapshot shut     = water_on(m);
    shut.valve.relay  = false;
    shut.valve.state  = ValveState::Closed;
    shut.valve.mode   = ValveMode::Closed;
    shut.system.phase = Phase::ValveClosed;
    expect(shut, "UV stays ON", "Main valve is shut");
    // UV OFF IN with the valve shut: nothing flows, and nothing will.
    Snapshot uv_only    = counting_down(m);
    uv_only.valve       = shut.valve;
    expect(uv_only, "", "HA can still turn off");
    // Warming up: the valve opens by itself, locked or not.
    Snapshot warming     = water_on(m);
    warming.valve.relay  = false;
    warming.valve.state  = ValveState::Closed;
    warming.uv.state     = UvState::Warming;
    warming.system.phase = Phase::UvWarming;
    expect(warming, "Water can come ON", "For plumbing: turn it off first");
  }
}

void test_actions_in_manual() {
  const Snapshot on = water_on(), off = water_off();
  Panel          p;
  p.press(Button::B, 0, &on);
  TEST_ASSERT_EQUAL(Item::Uv, p.selected());
  p.press(Button::C, 1, &on);
  TEST_ASSERT_EQUAL(Action::UvOff, p.armed());
  TEST_ASSERT_EQUAL(Action::UvOff, p.press(Button::C, 2, &on));
  TEST_ASSERT_EQUAL(Page::Overview, p.page());

  p.press(Button::B, 3, &on);
  p.press(Button::B, 4, &on);
  TEST_ASSERT_EQUAL(Item::Valve, p.selected());
  p.press(Button::C, 5, &on);
  TEST_ASSERT_EQUAL(Action::ValveClose, p.press(Button::C, 6, &on));

  p.press(Button::B, 7, &off);
  p.press(Button::C, 8, &off);
  TEST_ASSERT_EQUAL(Action::UvOn, p.press(Button::C, 9, &off));
  p.press(Button::B, 10, &off);
  p.press(Button::B, 11, &off);
  p.press(Button::C, 12, &off);
  TEST_ASSERT_EQUAL(Action::ValveOpen, p.press(Button::C, 13, &off));
}

void test_cancel_returns_to_control() {
  const Snapshot s = water_on();
  Panel          p;
  p.press(Button::B, 0, &s);
  p.press(Button::B, 1, &s);
  p.press(Button::C, 2, &s);
  p.press(Button::A, 3, &s);
  TEST_ASSERT_EQUAL(Page::Control, p.page());
  TEST_ASSERT_EQUAL(Item::Valve, p.selected());
}

// The confirmed action is the one on the screen, whatever HA did between the presses.
void test_confirm_keeps_its_action_when_the_state_changes() {
  const Snapshot on = water_on(ControlMode::Auto), off = water_off(ControlMode::Auto);
  Panel          p;
  p.press(Button::B, 0, &on);
  p.press(Button::C, 1, &on);
  TEST_ASSERT_EQUAL(Action::SystemOff, p.press(Button::C, 2, &off));
}

void test_off_now_is_offered_first_during_a_countdown() {
  const Snapshot s = counting_down(ControlMode::Auto);
  Panel          p;
  p.press(Button::B, 0, &s);
  TEST_ASSERT_EQUAL(Item::OffNow, p.selected());
  p.press(Button::C, 1, &s);
  TEST_ASSERT_EQUAL(Action::OffNow, p.press(Button::C, 2, &s));
  // Changing one's mind: the next item turns the system back on.
  p.press(Button::B, 3, &s);
  p.press(Button::B, 4, &s);
  p.press(Button::C, 5, &s);
  TEST_ASSERT_EQUAL(Action::SystemOn, p.press(Button::C, 6, &s));
}

// The countdown ends with "Off now" selected. C must not act on an item that wasn't on screen.
void test_selection_that_vanishes_is_not_acted_on() {
  const Snapshot before = counting_down(), after = water_off();
  Panel          p;
  p.press(Button::B, 0, &before);
  TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 1, &after));
  TEST_ASSERT_EQUAL(Action::None, p.armed());
  TEST_ASSERT_EQUAL(Item::Uv, p.selected());
}

// --- alerts taking the screen ---------------------------------------------------------------

// FR-UI4: C then always means clear.
void test_latch_closes_control_and_confirm() {
  const Snapshot ok = water_on(), bad = with_latch(water_off(), 1);
  for (bool armed : {false, true}) {
    Panel p;
    p.poll(0, &ok);
    p.press(Button::B, 1, &ok);
    if (armed) p.press(Button::C, 2, &ok);
    p.poll(3, &bad);
    TEST_ASSERT_EQUAL(Page::Overview, p.page());
    TEST_ASSERT_EQUAL(Action::None, p.armed());
    TEST_ASSERT_EQUAL(Action::None, p.press(Button::C, 4, &bad));
    TEST_ASSERT_EQUAL(Action::Clear, p.armed());
  }
}

// UV must be possible to turn off with a fault latched.
void test_control_opens_under_a_latch_when_asked() {
  const Snapshot bad = with_latch(water_on(), 1);
  Panel          p;
  p.poll(0, &bad);
  p.press(Button::B, 1, &bad);
  p.poll(2, &bad);
  TEST_ASSERT_EQUAL(Page::Control, p.page());
  p.press(Button::C, 3, &bad);
  TEST_ASSERT_EQUAL(Action::UvOff, p.press(Button::C, 4, &bad));
}

void test_new_alert_drops_an_open_clear() {
  const Snapshot one = with_warning(water_on(), 1), two = with_warning(water_on(), 2);
  Panel          p;
  p.poll(0, &one);
  p.press(Button::C, 1, &one);
  TEST_ASSERT_EQUAL(Action::Clear, p.armed());
  p.poll(2, &two);
  TEST_ASSERT_EQUAL(Action::None, p.armed());
  // In the same pass as the press, logic is told which alerts the screen could name.
  p.press(Button::C, 3, &two);
  const Snapshot three = with_warning(water_on(), 3);
  TEST_ASSERT_EQUAL(Action::Clear, p.press(Button::C, 4, &three));
  TEST_ASSERT_EQUAL_UINT32(2, p.shownSeq());
}

void test_fault_brings_back_the_overview() {
  const Snapshot ok = water_on(), f1 = with_latch(water_off(), 1), f2 = with_latch(water_off(), 2);
  Panel          p;
  p.poll(0, &ok);
  p.press(Button::A, 100, &ok);
  p.poll(200, &f1);
  TEST_ASSERT_EQUAL(Page::Overview, p.page());
  p.press(Button::A, 300, &f1);  // paging holds while the fault does
  p.poll(400, &f1);
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
  p.poll(500, &f2);
  TEST_ASSERT_EQUAL(Page::Overview, p.page());
}

void test_warning_does_not_take_the_screen() {
  const Snapshot ok = water_on(), w = with_warning(water_on(), 1);
  Panel          p;
  p.poll(0, &ok);
  p.press(Button::A, 1, &ok);
  p.poll(2, &w);
  TEST_ASSERT_EQUAL(Page::Alerts, p.page());
}

void test_idle_returns_to_the_overview() {
  const Snapshot s = water_on();
  for (Button b : {Button::A, Button::B}) {
    Panel p;
    p.press(b, 1000, &s);
    p.poll(1000 + ui::kIdleReturnMs - 1, &s);
    TEST_ASSERT_NOT_EQUAL(Page::Overview, p.page());
    p.poll(1000 + ui::kIdleReturnMs, &s);
    TEST_ASSERT_EQUAL(Page::Overview, p.page());
  }
}

// --- the ball valve reminder and refusals ---------------------------------------------------

void test_ball_valve_reminder_only_after_an_off() {
  const Snapshot on = water_on(), off = water_off();
  Snapshot       shut = water_on();  // the valve alone was closed
  shut.valve.state    = ValveState::Closed;
  Panel p;
  p.poll(0, &shut);
  p.poll(1, &on);
  TEST_ASSERT_FALSE(p.remind());  // power came back, or only the valve moved
  p.poll(2, &off);
  p.poll(3, &shut);  // UV warming
  TEST_ASSERT_FALSE(p.remind());
  p.poll(1000, &on);
  TEST_ASSERT_TRUE(p.remind());
  p.poll(1000 + ui::kRemindMs - 1, &on);
  TEST_ASSERT_TRUE(p.remind());
  p.poll(1000 + ui::kRemindMs, &on);
  TEST_ASSERT_FALSE(p.remind());
  p.poll(2000 + ui::kRemindMs, &off);
  p.poll(2001 + ui::kRemindMs, &on);
  TEST_ASSERT_TRUE(p.remind());
  p.poll(2002 + ui::kRemindMs, &off);
  TEST_ASSERT_FALSE(p.remind());
}

// FW-13: Droplet's flow says that the ball valve is open.
void test_flow_ends_the_reminder() {
  const Snapshot off = water_off();
  Snapshot       s   = water_on();
  uint32_t       t   = 0;
  Panel          p;
  auto droplet = [&s](config::FeatureMode m, int8_t fresh, uint32_t seq, float gpm) {
    s.features[static_cast<size_t>(config::Feature::Droplet)] = m;
    s.droplet.fresh        = fresh;
    s.droplet.interval.seq = seq;
    s.droplet.flow_gpm     = gpm;
  };
  auto reopen = [&](config::FeatureMode m) {
    droplet(m, 1, 7, 2.0f);  // the last draw before the off
    p.poll(t += 100, &off);
    p.poll(t += 100, &s);
    TEST_ASSERT_TRUE(p.remind());
  };
  using config::FeatureMode;
  auto after = [&](FeatureMode m, int8_t fresh, uint32_t seq, float gpm) {
    droplet(m, fresh, seq, gpm);
    p.poll(t += 100, &s);
    return p.remind();
  };
  reopen(FeatureMode::On);
  TEST_ASSERT_TRUE(after(FeatureMode::On, 1, 8, 2.0f));  // began before the valve opened
  TEST_ASSERT_TRUE(after(FeatureMode::On, 1, 9, 0.0f));
  TEST_ASSERT_TRUE(after(FeatureMode::On, 0, 10, 2.0f));
  TEST_ASSERT_TRUE(after(FeatureMode::On, 1, 10, NAN));
  TEST_ASSERT_TRUE(after(FeatureMode::On, -1, 0, NAN));
  TEST_ASSERT_TRUE(after(FeatureMode::Observe, 1, 11, 2.0f));
  TEST_ASSERT_FALSE(after(FeatureMode::On, 1, 11, 0.3f));
  TEST_ASSERT_FALSE(after(FeatureMode::On, 1, 12, 0.0f));  // and it stays away
  // Without Droplet, the time still ends it.
  reopen(FeatureMode::Observe);
  p.poll(t + ui::kRemindMs - 1, &s);
  TEST_ASSERT_TRUE(p.remind());
  p.poll(t + ui::kRemindMs, &s);
  TEST_ASSERT_FALSE(p.remind());
}

void test_refusal_shows_until_a_press_or_time() {
  const Snapshot s = water_off();
  Panel          p;
  p.refused("interlock: uv_not_ready", 100);
  View v = of(s);
  v.note = p.note();
  const Screen sc = shot(v);
  TEST_ASSERT_EQUAL_STRING("NOT DONE", banner(sc));
  TEST_ASSERT_EQUAL_STRING("UV isn't ready", banner_sub(sc));
  p.poll(100 + ui::kNoteMs, &s);
  TEST_ASSERT_NULL(p.note());
  p.refused("something_new", 200);
  TEST_ASSERT_EQUAL_STRING("Not possible now", p.note());
  p.press(Button::A, 201, &s);
  TEST_ASSERT_NULL(p.note());
}

// --- buzzer ---------------------------------------------------------------------------------

void test_buzzer() {
  Snapshot f = with_latch(water_off(), 1);
  {
    Panel p;  // off by default
    TEST_ASSERT_EQUAL(Beep::None, p.poll(0, &f));
    TEST_ASSERT_EQUAL(Beep::None, p.poll(ui::kAlarmRepeatMs, &f));
    TEST_ASSERT_FALSE(p.alarming());
  }
  f.buzzer = true;
  Panel p;  // a boot with a stored latch counts as new
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(0, &f));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(ui::kAlarmRepeatMs - 1, &f));
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(ui::kAlarmRepeatMs, &f));
  p.press(Button::A, ui::kAlarmRepeatMs + 1, &f);
  TEST_ASSERT_EQUAL(Beep::None, p.poll(3 * ui::kAlarmRepeatMs, &f));
  f.notify_seq = 2;
  TEST_ASSERT_EQUAL(Beep::Alarm, p.poll(3 * ui::kAlarmRepeatMs + 1, &f));
  Snapshot ok = water_on();
  ok.buzzer = true, ok.notify_seq = 2;
  TEST_ASSERT_EQUAL(Beep::None, p.poll(5 * ui::kAlarmRepeatMs, &ok));
  TEST_ASSERT_FALSE(p.alarming());
  Snapshot w = with_warning(ok, 3);
  TEST_ASSERT_EQUAL(Beep::Chirp, p.poll(5 * ui::kAlarmRepeatMs + 1, &w));
  TEST_ASSERT_EQUAL(Beep::None, p.poll(7 * ui::kAlarmRepeatMs, &w));
}

// --- screens --------------------------------------------------------------------------------

void expect_banner(const View& v, Color bg, const char* text, const char* sub = "") {
  const Screen sc = shot(v);
  TEST_ASSERT_EQUAL_STRING(text, banner(sc));
  TEST_ASSERT_EQUAL_STRING(sub, banner_sub(sc));
  TEST_ASSERT_EQUAL(bg, sc.block[0].bg);
  TEST_ASSERT_EQUAL(bg, ui::banner_color(v));
}

void test_banner_for_every_phase() {
  expect_banner(View{}, Color::Amber, "STARTING");
  Snapshot s = water_off();
  s.started  = false;
  expect_banner(of(s), Color::Amber, "STARTING");
  expect_banner(of(water_on()), Color::Green, "WATER ON");
  expect_banner(of(water_off()), Color::Gray, "WATER OFF");
  s             = water_off();
  s.system.locked = true;
  expect_banner(of(s), Color::Gray, "WATER OFF", "Locked at the panel");
  s               = water_on();
  s.system.locked = true;
  expect_banner(of(s), Color::Green, "WATER ON", "Locked at the panel");
  expect_banner(of(counting_down()), Color::Amber, "UV OFF IN 8:40");
  s                = water_off();
  s.system.on      = true;
  s.system.phase   = Phase::UvWait;
  s.system.phase_s = 65;
  expect_banner(of(s), Color::Amber, "UV ON IN 1:05");
  s.system.phase = Phase::UvWarming;
  expect_banner(of(s), Color::Amber, "UV WARMING 1:05");
  s.system.phase_s = -1;
  expect_banner(of(s), Color::Amber, "UV NOT READY");
  s.system.phase   = Phase::ValveWait;
  s.system.phase_s = 9;
  expect_banner(of(s), Color::Amber, "OPENING IN 0:09");
  s.system.phase = Phase::Testing;
  expect_banner(of(s), Color::Amber, "TESTING 0:09");
  s.system.phase = Phase::MainsLoss;
  expect_banner(of(s), Color::Amber, "MAINS OUT", "Water is off");
  s.system.phase = Phase::ValveClosed;
  expect_banner(of(s), Color::Gray, "VALVE SHUT");
  s.valve.closed_reason = interlock::ClosedReason::BranchLost;
  expect_banner(of(s), Color::Amber, "NO VALVE POWER");
  s             = water_on();
  s.valve.state = ValveState::Closed;  // the relay is on and DI 1 hasn't shown 12 V
  expect_banner(of(s), Color::Amber, "OPENING");
  s                     = water_on();
  s.valve.pending_close = true;
  s.valve.pending_s     = 42;
  expect_banner(of(s), Color::Amber, "CLOSING IN 0:42");
  s           = water_on();
  s.restart_s = 45;
  expect_banner(of(s), Color::Amber, "RESTART IN 0:45");
  s = with_latch(water_off(), 1);
  s.rollup = Rollup::Ok;  // the alert list is a tick behind
  expect_banner(of(s), Color::Red, "FAULT");
}

// Green only ever means water on with no alerts.
void test_green_banner_means_water_on() {
  for (int phase = 0; phase <= static_cast<int>(Phase::Fault); ++phase) {
    for (int bits = 0; bits < 32; ++bits) {
      Snapshot s     = water_on();
      s.system.phase = static_cast<Phase>(phase);
      if (bits & 1) s.valve.state = ValveState::Closed;
      if (bits & 2) s.alerts_shown = 1, s.rollup = Rollup::Attention;
      if (bits & 4) s.valve.pending_close = true;
      if (bits & 8) s.rollup = Rollup::Fault;
      if (bits & 16) s.started = false;
      const bool good = phase == static_cast<int>(Phase::On) && bits == 0;
      TEST_ASSERT_EQUAL(good, ui::banner_color(of(s)) == Color::Green);
    }
  }
}

void test_fault_banner_names_the_worst() {
  const alerts::AlertRecord recs[] = {
      rec(AlertId::UvFault, Severity::Alarm, "not ready"),
      rec(AlertId::PressureSwitchTripped, Severity::Alarm, "P1 11.4 psi")};
  Snapshot s    = with_latch(water_off(), 1);
  View     v    = of(s);
  v.recs        = recs;
  v.n_recs      = v.alert_count = 1;
  expect_banner(v, Color::Red, "UV FAULT");
  s.alerts_shown = 2;
  v.n_recs = v.alert_count = 2;
  expect_banner(v, Color::Red, "UV FAULT", "and 1 more");
  s.uv.pending   = interlock::Pending::Off;
  s.uv.pending_s = 61;
  expect_banner(v, Color::Red, "UV FAULT", "UV off in 1:01");
  // An alarm that doesn't move the valve says that water is still on.
  Snapshot low     = water_on();
  low.rollup       = Rollup::Fault;
  low.alerts_shown = low.to_clear = 1;
  View w                          = of(low);
  w.recs                          = recs + 1;
  w.n_recs = w.alert_count = 1;
  expect_banner(w, Color::Red, "Pressure switch tripped", "Water is on");
}

void test_warning_banner_and_reminder() {
  Snapshot s = with_warning(water_on(), 1);
  expect_banner(of(s), Color::Amber, "WATER ON: 1 alert");
  s.alerts_shown = 2;
  View v         = of(s);
  v.remind       = true;
  expect_banner(v, Color::Amber, "WATER ON: 2 alerts", "Open the ball valve");
  s = with_warning(water_off(), 1);
  expect_banner(of(s), Color::Amber, "WATER OFF: 1 alert");
}

void test_tiles() {
  Snapshot s = water_on();
  Screen   a = shot(of(s));
  SHOWS(a, "Ready");
  SHOWS(a, "Open");
  SHOWS(a, "Idle");
  SHOWS(a, "--");  // no pressure reading
  TEST_ASSERT_EQUAL(Color::Blue, a.block[1].bg);
  TEST_ASSERT_EQUAL(Color::Teal, a.block[2].bg);
  s.pump_on             = 1;
  s.features[0]         = config::FeatureMode::Observe;
  s.pressure.p[0].valid = true;
  s.pressure.p[0].psi   = 47.6f;
  a                     = shot(of(s));
  SHOWS(a, "Run");
  SHOWS(a, "48");
  const alerts::AlertRecord low[] = {rec(AlertId::LowPressure, Severity::Warning, "")};
  View                      v     = of(s);
  v.recs                          = low;
  v.n_recs = v.alert_count = 1;
  TEST_ASSERT_EQUAL(Color::Amber, shot(v).block[4].bg);

  s = water_off();
  a = shot(of(s));
  SHOWS(a, "Off");
  SHOWS(a, "Shut");
  // Each latch marks its part.
  s.uv.sense_fault_latched = true;
  TEST_ASSERT_EQUAL(Color::Red, shot(of(s)).block[1].bg);
  TEST_ASSERT_EQUAL(Color::Dark, shot(of(s)).block[2].bg);
  for (int i = 0; i < 3; ++i) {
    s                              = water_off();
    s.valve.circuit_fault_latched  = i == 0;
    s.valve.branch_fault_latched   = i == 1;
    s.system.interlock_latched     = i == 2;
    TEST_ASSERT_EQUAL(Color::Dark, shot(of(s)).block[1].bg);
    TEST_ASSERT_EQUAL(Color::Red, shot(of(s)).block[2].bg);
  }
}

void test_button_labels() {
  auto expect = [](const View& v, const char* a, const char* b, const char* c) {
    const Screen sc = shot(v);
    TEST_ASSERT_EQUAL_STRING(a, label(sc, Button::A));
    TEST_ASSERT_EQUAL_STRING(b, label(sc, Button::B));
    TEST_ASSERT_EQUAL_STRING(c, label(sc, Button::C));
  };
  const Snapshot on = water_on(), on_auto = water_on(ControlMode::Auto),
                 bad = with_latch(water_off(), 1);
  expect(View{}, "Info", "", "");
  expect(of(on), "Info", "Control", "");
  expect(of(bad), "Info", "Control", "Clear");
  View v = of(bad);
  for (Page p : {Page::Alerts, Page::Sensors, Page::Temperature, Page::Device}) {
    v.page = p;
    expect(v, "Next", "Control", "Clear");
  }
  v      = of(on);
  v.page = Page::Control;
  expect(v, "Back", "Next", "Change");
  v      = of(on_auto);
  v.page = Page::Control;
  expect(v, "Back", "Next", "Change");
  v.armed = Action::SystemOff;
  expect(v, "Cancel", "", "Yes");
}

void test_control_marks_the_selected_item() {
  const Snapshot s = water_on();
  View           v = of(s);
  v.page           = Page::Control;
  v.selected       = Item::Valve;
  const Screen sc  = shot(v);
  TEST_ASSERT_FALSE(sc.block[1].frame);
  TEST_ASSERT_TRUE(sc.block[2].frame);
  SHOWS(sc, "CONTROL (manual)");
  SHOWS(sc, "is ON");
  SHOWS(sc, "is OPEN");
}

// FR-UI4: every off says to close the ball valve, and nothing else does.
void test_confirm_screens() {
  const Snapshot on = water_on();
  for (Action a : {Action::SystemOn, Action::SystemOff, Action::UvOn, Action::UvOff,
                   Action::ValveOpen, Action::ValveClose, Action::OffNow}) {
    View v           = of(on);
    v.armed          = a;
    const Screen sc  = shot(v);
    const bool   off = a == Action::SystemOff || a == Action::UvOff || a == Action::OffNow;
    TEST_ASSERT_EQUAL(ui::Layout::Confirm, sc.layout);
    TEST_ASSERT_GREATER_OR_EQUAL(3, sc.block[0].n);
    TEST_ASSERT_EQUAL(off, shows(sc, "Close ball valve first"));
  }
  View v  = of(on);
  v.armed = Action::UvOff;
  SHOWS(shot(v), "ON > OFF");
}

void test_clear_screen_names_what_it_clears() {
  alerts::AlertRecord recs[] = {rec(AlertId::UvFault, Severity::Alarm, ""),
                                rec(AlertId::LampAge, Severity::Warning, ""),
                                rec(AlertId::ConfigReset, Severity::Warning, ""),
                                rec(AlertId::PumpShortCycle, Severity::Warning, "")};
  Snapshot s    = with_latch(water_off(), 1);
  View     v    = of(s);
  v.recs        = recs;
  v.n_recs = v.alert_count = 4;
  v.armed                  = Action::Clear;
  recs[1].acked            = true;  // seen already, and one that's only logged
  recs[2].acked            = true;
  recs[3].log_only         = true;
  Screen sc                = shot(v);
  SHOWS(sc, "Clear this?");
  SHOWS(sc, "UV fault");
  SHOWS(sc, "Valve stays shut");
  TEST_ASSERT_FALSE(shows(sc, "UV lamp age"));
  recs[1].acked = false;
  s.to_clear    = 2;
  sc            = shot(v);
  SHOWS(sc, "Clear 2 alerts?");
  SHOWS(sc, "UV lamp age");
  recs[2].acked = false;
  s.to_clear    = 3;
  SHOWS(shot(v), "and 2 more");
  // In `auto` with the system on, clearing lets the valve open by itself. Say so.
  s.control_mode = ControlMode::Auto;
  s.system.on    = true;
  s.valve.mode   = ValveMode::Auto;
  SHOWS(shot(v), "Valve can open again");
  s.system.on = false;
  SHOWS(shot(v), "Valve stays shut");
  s = with_warning(water_on(), 1);
  SHOWS(shot(v), "Marks as seen");
}

void test_alert_page() {
  const Snapshot      s = with_latch(water_off(), 1);
  View                v = of(s);
  v.page                = Page::Alerts;
  SHOWS(shot(v), "No alerts");
  alerts::AlertRecord recs[] = {
      rec(AlertId::UvFault, Severity::Alarm, "Not ready 300 s after warm-up began, long text"),
      rec(AlertId::LampAge, Severity::Warning, ""), rec(AlertId::ConfigReset, Severity::Warning, ""),
      rec(AlertId::PumpShortCycle, Severity::Warning, ""), rec(AlertId::LowPressure, Severity::Warning, "")};
  recs[1].acked = true;
  v.recs        = recs;
  v.n_recs = v.alert_count = 4;
  Screen sc                = shot(v);
  SHOWS(sc, "UV fault");
  TEST_ASSERT_EQUAL(Color::Red, sc.block[1].bg);
  SHOWS(sc, "Not ready 300 s after");
  SHOWS(sc, "warm-up began, long text");
  SHOWS(sc, "seen");
  SHOWS(sc, "and 2 more");
  std::snprintf(recs[0].reason, sizeof recs[0].reason, "Not ready 300 s");
  sc = shot(v);
  SHOWS(sc, "Pump short cycle");  // exactly as many as fit
  v.n_recs = v.alert_count = 5;
  sc                       = shot(v);
  TEST_ASSERT_FALSE(shows(sc, "Pump short cycle"));
  SHOWS(sc, "and 2 more");
}

void test_sensor_and_device_pages() {
  Snapshot s           = water_on();
  s.mono_s             = 2 * 86400 + 3 * 3600 + 4 * 60;
  s.lamp.lamp_h_tenths = 12345;
  s.lamp.lamp_d        = 30;
  View v               = of(s);
  v.page               = Page::Sensors;
  SHOWS(shot(v), "off, mains on");
  SHOWS(shot(v), "1234 h, 30 days");
  s.features[0]         = config::FeatureMode::Observe;
  s.pressure.p[0].valid = true;
  s.pressure.p[0].psi   = 52.34f;
  SHOWS(shot(v), "52.3 psi");
  SHOWS(shot(v), "--");  // P2 and the drop

  v.page = Page::Device;
  SHOWS(shot(v), "starting");
  ui::NetView n{};
  n.configured = n.wifi_up = true;
  n.rssi_dbm               = -67;
  std::snprintf(n.ip, sizeof n.ip, "192.168.1.50");
  std::snprintf(n.fw, sizeof n.fw, "0.1.0+g1a2b3c4");
  v.net     = &n;
  Screen sc = shot(v);
  for (const char* t : {"-67 dBm", "192.168.1.50", "down", "0.1.0+g1a2b3c4", "2d 03:04"}) SHOWS(sc, t);
  n.configured = n.wifi_up = false;
  SHOWS(shot(v), "not set");
}

Snapshot with_probes(float tank, float uv, float air) {
  Snapshot s = water_on();
  s.features[static_cast<size_t>(config::Feature::Temperature)] = config::FeatureMode::Observe;
  s.temperature.p[0].f = tank;
  s.temperature.p[1].f = uv;
  s.temperature.p[2].f = air;
  return s;
}

// The page's row `i`: its name, its value and its color.
void expect_row(const Snapshot& s, int i, const char* name, const char* value, Color fg) {
  View v          = of(s);
  v.page          = Page::Temperature;
  const Screen sc = shot(v);
  TEST_ASSERT_EQUAL(1 + 3 + 3, sc.n);  // the title, the probes, the buttons
  const ui::Block& b = sc.block[1 + i];
  TEST_ASSERT_EQUAL_STRING(name, b.line[0].s);
  TEST_ASSERT_EQUAL_STRING(value, b.line[1].s);
  TEST_ASSERT_EQUAL(fg, b.fg);
}

void test_temperature_page() {
  Snapshot s = with_probes(69.24f, 104.0f, -3.55f);
  for (auto m : {config::FeatureMode::Observe, config::FeatureMode::On}) {
    s.features[static_cast<size_t>(config::Feature::Temperature)] = m;
    expect_row(s, 0, "Tank", "69.2 F", Color::White);
    expect_row(s, 1, "UV chamber", "104.0 F", Color::White);
    expect_row(s, 2, "Pipe air", "-3.5 F", Color::White);
  }
  View v = of(s);
  v.page = Page::Temperature;
  SHOWS(shot(v), "TEMPERATURE");
  v.snap = nullptr;  // before logic's first tick
  TEST_ASSERT_EQUAL(1 + 3, shot(v).n);
}

// Each case leaves a plausible number in `f`, which must not reach the screen.
void test_temperature_page_never_shows_a_bad_probe_as_a_number() {
  using temperature::Fault;
  const struct {
    Fault       fault;
    const char* text;
  } kCases[] = {{Fault::Open, "probe open"},
                {Fault::Short, "probe shorted"},
                {Fault::Rail, "no reading"},
                {Fault::Modbus, "no reading"}};
  for (const auto& c : kCases) {
    Snapshot s            = with_probes(69.0f, 69.0f, 69.0f);
    s.temperature.p[1].fault = c.fault;
    expect_row(s, 0, "Tank", "69.0 F", Color::White);
    expect_row(s, 1, "UV chamber", c.text, Color::Amber);
    expect_row(s, 2, "Pipe air", "69.0 F", Color::White);
  }
  // The average is still filling.
  expect_row(with_probes(NAN, 69.0f, 69.0f), 0, "Tank", "--", Color::White);
  // `off`, whatever the last values were.
  Snapshot s = with_probes(69.0f, 69.0f, 69.0f);
  s.temperature.p[2].fault = Fault::Open;
  s.features[static_cast<size_t>(config::Feature::Temperature)] = config::FeatureMode::Off;
  expect_row(s, 0, "Tank", "off", Color::White);
  expect_row(s, 1, "UV chamber", "off", Color::White);
  expect_row(s, 2, "Pipe air", "off", Color::White);
}

void test_simulation_is_marked() {
  const Snapshot s = water_on();
  View           v = of(s);
  v.sim            = true;
  TEST_ASSERT_EQUAL_STRING("SIMULATION: relays off", banner_sub(shot(v)));
  v.page = Page::Sensors;
  SHOWS(shot(v), "SENSORS (SIM)");
}

// --- painting -------------------------------------------------------------------------------

class CountingCanvas : public ui::Canvas {
 public:
  int   clears = 0, begins = 0, ends = 0, texts = 0, locks = 0;
  Ink   last = Ink::Bg;  // the previous shape's, and the block's text color
  Color fg   = Color::White;
  void clearPanel() override { ++clears; }
  void begin(int16_t x, int16_t y, int16_t w, int16_t h, Color, Color f) override {
    TEST_ASSERT_TRUE(x >= 0 && y >= 0 && x + w <= ui::kWidth && y + h <= ui::kHeight);
    ++begins;
    fg   = f;
    last = Ink::Bg;
  }
  void rect(int16_t, int16_t, int16_t, int16_t, Ink ink) override { last = ink; }
  void disc(int16_t, int16_t, int16_t, Ink ink) override {
    if (ink == Ink::Lock) {
      ++locks;
      // On a bright banner, which has black text, the yellow needs its black patch.
      if (fg == Color::Black) TEST_ASSERT_TRUE(last == Ink::Fg);
    }
    last = ink;
  }
  void    triangle(int16_t, int16_t, int16_t, int16_t, int16_t, int16_t) override {}
  int16_t textWidth(ui::Font f, const char* s) override {
    return static_cast<int16_t>(std::strlen(s) * (8 + 4 * static_cast<size_t>(f)));
  }
  void text(ui::Font, const char*, int16_t x, int16_t) override {
    TEST_ASSERT_TRUE(x >= 0);
    ++texts;
  }
  void end() override { ++ends; }
};

// The padlock is yellow on every page while locked, whatever the banner's color.
void test_padlock_is_painted_yellow() {
  for (bool lock : {false, true}) {
    for (Snapshot s : {water_on(), water_off(), counting_down(), with_latch(water_off(), 1)}) {
      s.system.locked = lock;
      View v          = of(s);
      for (Page p : {Page::Overview, Page::Alerts, Page::Sensors, Page::Temperature, Page::Device, Page::Control}) {
        v.page = p;
        CountingCanvas c;
        Screen         shown{};
        bool           first = true;
        ui::paint(shot(v), &shown, &first, &c);
        TEST_ASSERT_EQUAL(lock ? 1 : 0, c.locks);
      }
    }
  }
}

// Only what changed is drawn, so the screen doesn't flicker and the SPI bus stays free.
void test_paint_draws_only_what_changed() {
  CountingCanvas c;
  Screen         shown{};
  bool           first = true;
  Snapshot       s     = counting_down();
  TEST_ASSERT_EQUAL(8, ui::paint(shot(of(s)), &shown, &first, &c));
  TEST_ASSERT_EQUAL(1, c.clears);
  TEST_ASSERT_EQUAL(0, ui::paint(shot(of(s)), &shown, &first, &c));
  s.system.phase_s = 519;
  TEST_ASSERT_EQUAL(1, ui::paint(shot(of(s)), &shown, &first, &c));  // the banner
  s.pump_on = 1;
  TEST_ASSERT_EQUAL(1, ui::paint(shot(of(s)), &shown, &first, &c));
  TEST_ASSERT_EQUAL(1, c.clears);
  View v = of(s);
  v.page = Page::Sensors;
  TEST_ASSERT_EQUAL(9, ui::paint(shot(v), &shown, &first, &c));
  TEST_ASSERT_EQUAL(2, c.clears);
  TEST_ASSERT_EQUAL(c.begins, c.ends);
}

// A list that gets shorter leaves nothing behind.
void test_paint_clears_rows_that_went_away() {
  CountingCanvas            c;
  Screen                    shown{};
  bool                      first  = true;
  const Snapshot            s      = with_warning(water_on(), 1);
  const alerts::AlertRecord recs[] = {rec(AlertId::LampAge, Severity::Warning, ""),
                                      rec(AlertId::ConfigReset, Severity::Warning, "")};
  View v                           = of(s);
  v.page                           = Page::Alerts;
  v.recs                           = recs;
  v.n_recs = v.alert_count = 2;
  ui::paint(shot(v), &shown, &first, &c);
  v.n_recs = v.alert_count = 1;
  ui::paint(shot(v), &shown, &first, &c);
  TEST_ASSERT_EQUAL(2, c.clears);
}

void test_a_long_reason_wraps() {
  const Snapshot            s      = with_warning(water_on(), 1);
  const alerts::AlertRecord recs[] = {
      rec(AlertId::ValveCloseUnconfirmed, Severity::Warning,
          "May be part open: 47 s of power. Backup: manual gate valve"),
      rec(AlertId::LampAge, Severity::Warning, "")};
  View v = of(s);
  v.page = Page::Alerts;
  v.recs = recs;
  v.n_recs = v.alert_count = 2;
  const Screen sc          = shot(v);
  TEST_ASSERT_EQUAL_STRING("May be part open: 47 s of", sc.block[2].line[0].s);
  TEST_ASSERT_EQUAL_STRING("power. Backup: manual", sc.block[3].line[0].s);
  TEST_ASSERT_EQUAL_STRING("gate valve", sc.block[4].line[0].s);
  TEST_ASSERT_EQUAL_STRING(alerts::info(AlertId::LampAge).title, sc.block[5].line[0].s);
}

// --- on the whole model ---------------------------------------------------------------------

namespace {

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    auto it = data.find(key);
    *len    = it == data.end() ? 0 : it->second.size();
    if (*len == 0 || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t len) override {
    data[key].assign(d, d + len);
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

// io at 25 Hz and logic at 2 Hz, with ui on each logic tick. A press reaches logic as in tasks.cpp.
struct Unit {
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl;
  debounce::Debouncer    di;
  sim::Plant             plant;
  Panel                  panel;
  uint32_t               ms = 0;

  explicit Unit(ControlMode m) : ctl(cfg, nvs, reg) {
    plant.warm_s = 20;
    cfg.setControlMode(m);
    cfg.set(config::Key::UvMinOnS, 90);
    cfg.set(config::Key::UvMinOffS, 60);
    ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
    run_s(2);
  }
  clock::Now now() const { return clock::Now{ms / 1000, 1800000000 + ms / 1000, ms}; }
  void       step() {
    ms += 40;
    di.sample(plant.inputs(ctl.outputs(), now().mono_s));
    if (ms % 500 < 40) {
      ctl.tick(controller::DiFrame{di.levels(), di.valid()}, now());
      poll();
    }
  }
  void poll() {
    const Snapshot s = ctl.snapshot(now());
    panel.poll(ms, &s);
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) step();
  }
  // Presses, and does what the logic task does with the action.
  Action press(Button b) {
    const Snapshot s = ctl.snapshot(now());
    const Action   a = panel.press(b, ms, &s);
    if (a != Action::None) {
      const interlock::CmdResult r = ui::perform(a, panel.shownSeq(), &ctl, now());
      if (r.result == interlock::Result::Rejected) panel.refused(r.reason, ms);
    }
    return a;
  }
  void presses(const char* keys) {
    for (; *keys; ++keys) press(*keys == 'a' ? Button::A : *keys == 'b' ? Button::B : Button::C);
  }
  bool locked() const { return ctl.interlock().locked(); }
  bool uv() const { return ctl.outputs().uv_power; }
  bool valve() const { return ctl.outputs().valve_relay; }
};

}  // namespace

void test_auto_off_and_on_at_the_panel() {
  Unit u(ControlMode::Auto);
  u.presses("bcc");  // system on
  u.run_s(120);
  TEST_ASSERT_TRUE(u.uv() && u.valve());
  TEST_ASSERT_TRUE(u.panel.remind());
  u.run_s(60);  // past the minimum on-time
  u.presses("bcc");
  TEST_ASSERT_TRUE(u.panel.lockHint());
  u.run_s(12);
  TEST_ASSERT_FALSE(u.uv() || u.valve());
  TEST_ASSERT_EQUAL(interlock::TestResult::Passed, u.ctl.interlock().lastTest().result);
  // Locked, only the panel turns it back on.
  u.presses("bbcc");
  TEST_ASSERT_TRUE(u.locked());
  u.poll();
  TEST_ASSERT_FALSE(u.panel.lockHint());
  TEST_ASSERT_EQUAL(interlock::Result::Rejected,
                    u.ctl.systemCommand(interlock::SystemCmd::On, u.now()).result);
  u.presses("bcc");
  u.run_s(120);
  TEST_ASSERT_TRUE(u.uv() && u.valve());
  u.presses("bbcc");  // unlocked in one step, with the water on
  TEST_ASSERT_FALSE(u.locked());
  TEST_ASSERT_TRUE(u.uv() && u.valve());
}

// What the panel turned off, HA turns on, unless it's locked.
void test_ha_turns_on_after_a_panel_off() {
  Unit u(ControlMode::Auto);
  u.presses("bcc");
  u.run_s(200);
  u.presses("bcc");
  u.run_s(20);
  TEST_ASSERT_FALSE(u.uv() || u.valve());
  TEST_ASSERT_NOT_EQUAL(interlock::Result::Rejected,
                        u.ctl.systemCommand(interlock::SystemCmd::On, u.now()).result);
  u.run_s(120);
  TEST_ASSERT_TRUE(u.uv() && u.valve());
}

void test_manual_uv_then_valve() {
  Unit u(ControlMode::Manual);
  u.presses("bbcc");  // the valve first: refused, and the overview says why
  TEST_ASSERT_FALSE(u.uv());
  TEST_ASSERT_NOT_NULL(u.panel.note());
  u.presses("bcc");
  u.run_s(65);
  TEST_ASSERT_TRUE(u.uv());
  u.presses("bbcc");  // opens once UV is ready
  u.run_s(60);
  TEST_ASSERT_TRUE(u.valve());
  u.run_s(60);
  u.presses("bbcc");
  u.run_s(2);
  TEST_ASSERT_TRUE(u.uv());
  TEST_ASSERT_FALSE(u.valve());
}

void test_off_now_skips_the_countdown_and_the_test() {
  for (ControlMode m : {ControlMode::Auto, ControlMode::Manual}) {
    Unit u(m);
    u.ctl.systemCommand(interlock::SystemCmd::On, u.now());
    u.run_s(100);
    TEST_ASSERT_TRUE(u.valve());
    u.presses("bcc");  // off: UV has been on for less than its minimum
    u.run_s(1);
    TEST_ASSERT_TRUE(u.uv() && u.valve());
    u.presses("bcc");
    TEST_ASSERT_FALSE(u.uv() || u.valve());
    TEST_ASSERT_EQUAL(interlock::TestResult::None, u.ctl.interlock().lastTest().result);
  }
}

void test_auto_reopens_a_valve_closed_alone() {
  Unit u(ControlMode::Auto);
  u.presses("bcc");
  u.run_s(200);
  u.ctl.valveCommand(interlock::ValveCmd::Closed, u.now());
  u.run_s(40);
  TEST_ASSERT_TRUE(u.uv() && !u.valve());
  u.presses("bbcc");
  u.run_s(2);
  TEST_ASSERT_TRUE(u.uv() && u.valve());
}

void test_clear_on_the_model() {
  Unit u(ControlMode::Manual);
  u.plant.lamp_ok = false;
  u.presses("bcc");
  u.run_s(60 + 300 + 5);
  TEST_ASSERT_TRUE(u.ctl.interlock().latched(AlertId::UvFault));
  u.reg.raise(AlertId::LampAge, Severity::Warning, "11 months", u.now());
  u.reg.raise(AlertId::PumpShortCycle, Severity::Warning, "x", u.now());  // log-only
  u.poll();
  // An alert between the confirm screen and logic: nothing is cleared.
  u.press(Button::C);
  u.reg.raise(AlertId::ConfigReset, Severity::Warning, "x", u.now());
  TEST_ASSERT_EQUAL(Action::Clear, u.press(Button::C));
  TEST_ASSERT_TRUE(u.ctl.interlock().anyLatch());
  TEST_ASSERT_EQUAL_STRING("New alert: look first", u.panel.note());
  u.poll();
  u.presses("cc");
  TEST_ASSERT_FALSE(u.ctl.interlock().anyLatch());
  TEST_ASSERT_EQUAL(0, u.ctl.snapshot(u.now()).to_clear);
  alerts::AlertRecord recs[8];
  const size_t        n = u.reg.snapshot(recs, 8);
  for (size_t i = 0; i < n; ++i) TEST_ASSERT_EQUAL(recs[i].id != AlertId::PumpShortCycle, recs[i].acked);
  TEST_ASSERT_FALSE(u.valve());
}

// Random presses, HA commands and faults. A latch goes away only on a confirmed Clear, the lock
// changes only on a confirmed Lock or Unlock, HA turns nothing on while locked, and the valve is never on with a latch.
void test_random_presses_keep_the_rules() {
  std::mt19937 rng(28);
  auto         pick = [&rng](uint32_t n) { return rng() % n; };
  int          clears = 0, locks = 0;
  for (int run = 0; run < 40; ++run) {
    Unit u(run % 2 ? ControlMode::Auto : ControlMode::Manual);
    for (int i = 0; i < 1500; ++i) {
      const uint8_t latches = u.ctl.interlock().latchMask();
      const bool    locked  = u.locked();
      const bool    was_on  = u.ctl.interlock().systemOn();
      Action        did     = Action::None;
      switch (pick(8)) {
        case 0: u.press(Button::A); break;
        case 1: did = u.press(Button::B); TEST_ASSERT_EQUAL(Action::None, did); break;
        case 2:
        case 3: {
          const Action armed = u.panel.armed();
          did                = u.press(Button::C);
          if (did != Action::None) TEST_ASSERT_EQUAL(armed, did);
          break;
        }
        case 4: u.ctl.systemCommand(pick(2) ? interlock::SystemCmd::On : interlock::SystemCmd::Off, u.now()); break;
        case 5: u.ctl.valveCommand(pick(2) ? interlock::ValveCmd::OpenRequest : interlock::ValveCmd::Closed, u.now()); break;
        case 6:
          if (pick(10) == 0) u.plant.lamp_ok = !u.plant.lamp_ok;
          if (pick(10) == 0) u.plant.fuse_ok = !u.plant.fuse_ok;
          break;
        default: break;
      }
      if (latches & ~u.ctl.interlock().latchMask()) {
        TEST_ASSERT_EQUAL(Action::Clear, did);
        ++clears;
      }
      if (u.locked() != locked) {
        TEST_ASSERT_EQUAL(locked ? Action::Unlock : Action::Lock, did);
        ++locks;
      }
      if (locked && !was_on && did == Action::None) TEST_ASSERT_FALSE(u.ctl.interlock().systemOn());
      const uint8_t before = u.ctl.interlock().latchMask();
      u.run_s(pick(10) == 0 ? 30 : 1);
      TEST_ASSERT_EQUAL(0, before & ~u.ctl.interlock().latchMask());
      if (u.ctl.interlock().anyLatch()) TEST_ASSERT_FALSE(u.valve());
    }
  }
  TEST_ASSERT_GREATER_THAN(20, clears);
  TEST_ASSERT_GREATER_THAN(20, locks);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_a_steps_through_the_info_pages);
  RUN_TEST(test_b_opens_control_from_any_page_and_a_goes_back);
  RUN_TEST(test_before_logic_runs_only_a_works);
  RUN_TEST(test_c_does_nothing_with_nothing_to_clear);
  RUN_TEST(test_c_twice_clears_from_every_page);
  RUN_TEST(test_confirm_cancels_on_a_b_or_time);
  RUN_TEST(test_control_items_by_mode);
  RUN_TEST(test_lock_hint);
  RUN_TEST(test_lock_shows_on_every_page);
  RUN_TEST(test_lock_says_whether_water_can_flow);
  RUN_TEST(test_ha_turns_on_after_a_panel_off);
  RUN_TEST(test_actions_in_manual);
  RUN_TEST(test_cancel_returns_to_control);
  RUN_TEST(test_confirm_keeps_its_action_when_the_state_changes);
  RUN_TEST(test_off_now_is_offered_first_during_a_countdown);
  RUN_TEST(test_selection_that_vanishes_is_not_acted_on);
  RUN_TEST(test_latch_closes_control_and_confirm);
  RUN_TEST(test_control_opens_under_a_latch_when_asked);
  RUN_TEST(test_new_alert_drops_an_open_clear);
  RUN_TEST(test_fault_brings_back_the_overview);
  RUN_TEST(test_warning_does_not_take_the_screen);
  RUN_TEST(test_idle_returns_to_the_overview);
  RUN_TEST(test_ball_valve_reminder_only_after_an_off);
  RUN_TEST(test_flow_ends_the_reminder);
  RUN_TEST(test_refusal_shows_until_a_press_or_time);
  RUN_TEST(test_buzzer);
  RUN_TEST(test_banner_for_every_phase);
  RUN_TEST(test_green_banner_means_water_on);
  RUN_TEST(test_fault_banner_names_the_worst);
  RUN_TEST(test_warning_banner_and_reminder);
  RUN_TEST(test_tiles);
  RUN_TEST(test_button_labels);
  RUN_TEST(test_control_marks_the_selected_item);
  RUN_TEST(test_confirm_screens);
  RUN_TEST(test_clear_screen_names_what_it_clears);
  RUN_TEST(test_alert_page);
  RUN_TEST(test_a_long_reason_wraps);
  RUN_TEST(test_sensor_and_device_pages);
  RUN_TEST(test_temperature_page);
  RUN_TEST(test_temperature_page_never_shows_a_bad_probe_as_a_number);
  RUN_TEST(test_simulation_is_marked);
  RUN_TEST(test_padlock_is_painted_yellow);
  RUN_TEST(test_paint_draws_only_what_changed);
  RUN_TEST(test_paint_clears_rows_that_went_away);
  RUN_TEST(test_auto_off_and_on_at_the_panel);
  RUN_TEST(test_manual_uv_then_valve);
  RUN_TEST(test_off_now_skips_the_countdown_and_the_test);
  RUN_TEST(test_auto_reopens_a_valve_closed_alone);
  RUN_TEST(test_clear_on_the_model);
  RUN_TEST(test_random_presses_keep_the_rules);
  return UNITY_END();
}

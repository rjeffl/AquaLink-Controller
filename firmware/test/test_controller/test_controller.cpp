// SPDX-License-Identifier: MIT
//
// FW-06: the logic model with the simulated plant, run through the debouncer as on the
// device. FW-06's done-when on the host: a scripted UV fault latches, holds across a
// reboot, and clears only from the button (through the confirm guard). Also mode
// persistence, input settling, the invalid-input rule, boot alerts and DI 4 pump state.

#include <unity.h>

#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/interlock.h"
#include "logic/sim_plant.h"
#include "storage/nvs_store.h"
#include "ui/confirm.h"

using namespace aqualink;
using alerts::AlertId;
using controller::BootReason;
using controller::Controller;
using controller::DiFrame;
using interlock::UvCmd;
using interlock::ValveCmd;

namespace {

constexpr int64_t kT0 = 1800000000;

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

// One boot: io at 25 Hz through the debouncer, logic at 2 Hz, as the tasks run it.
struct Unit {
  FakeNvs&                 nvs;
  config::Config           cfg;
  alerts::AlertRegistry    reg;
  Controller               ctl;
  debounce::Debouncer      di;
  sim::Plant&              plant;
  ui::ConfirmGuard         guard;
  uint64_t                 ms = 0;

  Unit(FakeNvs& n, sim::Plant& p, config::ControlMode mode = config::ControlMode::Manual,
       BootReason reason = BootReason::PowerOn)
      : nvs(n), ctl(cfg, n, reg), plant(p) {
    cfg.setControlMode(mode);
    storage::LoadReport rep{};
    ctl.begin(reason, rep, now());
  }

  clock::Now now() const {
    return clock::Now{static_cast<uint32_t>(ms / 1000), kT0 + static_cast<int64_t>(ms / 1000),
                      static_cast<uint32_t>(ms)};
  }
  // Advances 40 ms: one io pass, and a logic tick every 500 ms.
  void step() {
    ms += 40;
    di.sample(plant.inputs(ctl.outputs(), now().mono_s));
    if (ms % 500 < 40) ctl.tick(DiFrame{di.levels(), di.valid()}, now());
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) step();
  }
  bool uv() const { return ctl.outputs().uv_power; }
  bool valve() const { return ctl.outputs().valve_relay; }
  ui::Action press(ui::Button b) {
    auto s = ctl.snapshot(now());
    return guard.press(b, static_cast<uint32_t>(ms), s.shutdown_held, s.any_latch);
  }
};

bool latch_stored(FakeNvs& nvs, AlertId id) {
  storage::LatchStore s(nvs);
  s.load();
  return s.isSet(id);
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_relays_off_until_inputs_settle() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  TEST_ASSERT_FALSE(u.ctl.snapshot(u.now()).started);
  u.ctl.tick(DiFrame{0xFF, 0x00}, u.now());  // nothing valid yet
  TEST_ASSERT_FALSE(u.ctl.snapshot(u.now()).started);
  TEST_ASSERT_FALSE(u.uv());
  u.run_s(1);
  TEST_ASSERT_TRUE(u.ctl.snapshot(u.now()).started);
}

void test_happy_path_opens_valve() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  u.run_s(1);
  u.ctl.uvCommand(UvCmd::On, u.now());
  u.ctl.valveCommand(ValveCmd::OpenRequest, u.now());
  u.run_s(300 + 60 + 40);  // min off-time from boot, warm-up, dwell
  TEST_ASSERT_TRUE(u.uv());
  TEST_ASSERT_TRUE(u.valve());
  TEST_ASSERT_EQUAL(interlock::ValveState::Open, u.ctl.snapshot(u.now()).valve.state);
}

// FW-06 done-when, on the host.
void test_scripted_uv_fault_latches_holds_across_reboot_and_clears_only_from_button() {
  FakeNvs    nvs;
  sim::Plant p;
  p.lamp_ok = false;  // the scripted fault: the Viqua never reports ready
  {
    Unit u(nvs, p);
    u.run_s(1);
    u.ctl.uvCommand(UvCmd::On, u.now());
    u.run_s(300 + 300 + 5);  // min off-time, then the FR-UV3 warm-up timeout
    TEST_ASSERT_TRUE(u.ctl.interlock().latched(AlertId::UvFault));
    TEST_ASSERT_TRUE(latch_stored(nvs, AlertId::UvFault));
    TEST_ASSERT_FALSE(u.valve());
    TEST_ASSERT_EQUAL(alerts::Rollup::Fault, u.ctl.snapshot(u.now()).rollup);
  }

  // Reboot (a watchdog reset, say). The lamp is fixed, but the latch holds.
  p         = sim::Plant{};
  Unit u(nvs, p, config::ControlMode::Auto, BootReason::Watchdog);
  u.run_s(2);
  TEST_ASSERT_TRUE(u.ctl.interlock().latched(AlertId::UvFault));
  TEST_ASSERT_TRUE(u.reg.listed(AlertId::UvFault));
  TEST_ASSERT_TRUE(u.reg.listed(AlertId::UnexpectedReset));

  // Nothing but the panel clears it: every command and every ack.
  u.ctl.uvCommand(UvCmd::On, u.now());
  u.ctl.uvCommand(UvCmd::Off, u.now());
  u.ctl.uvCommand(UvCmd::Auto, u.now());
  u.ctl.valveCommand(ValveCmd::Auto, u.now());
  u.ctl.valveCommand(ValveCmd::Closed, u.now());
  TEST_ASSERT_EQUAL(alerts::AckResult::RequiresPanel,
                    u.ctl.ack(AlertId::UvFault, alerts::AckSource::Remote, u.now()));
  u.ctl.ackAllInfo(alerts::AckSource::Remote, u.now());
  u.ctl.lampReplaced(u.now());
  u.run_s(700);
  TEST_ASSERT_TRUE(u.ctl.interlock().latched(AlertId::UvFault));
  TEST_ASSERT_FALSE(u.valve());

  // One press of C only arms; the confirm guard needs a second within the window.
  TEST_ASSERT_EQUAL(ui::Action::None, u.press(ui::Button::C));
  TEST_ASSERT_EQUAL(ui::Action::ClearLatches, u.guard.armed());
  u.run_s(6);  // window runs out
  TEST_ASSERT_EQUAL(ui::Action::None, u.press(ui::Button::A));
  TEST_ASSERT_EQUAL(ui::Action::None, u.press(ui::Button::C));
  TEST_ASSERT_EQUAL(ui::Action::ClearLatches, u.press(ui::Button::C));
  u.ctl.panelClear(u.now());
  TEST_ASSERT_FALSE(u.ctl.interlock().latched(AlertId::UvFault));
  TEST_ASSERT_FALSE(latch_stored(nvs, AlertId::UvFault));
  TEST_ASSERT_FALSE(u.reg.listed(AlertId::UvFault));
}

void test_modes_persist_across_reboot_in_auto() {
  FakeNvs    nvs;
  sim::Plant p;
  {
    Unit u(nvs, p, config::ControlMode::Auto);
    u.run_s(1);
    u.ctl.uvCommand(UvCmd::Auto, u.now());
    u.ctl.valveCommand(ValveCmd::Auto, u.now());
    u.run_s(1);
    TEST_ASSERT_TRUE(u.ctl.modesWrites() >= 1);
  }
  Unit u(nvs, p, config::ControlMode::Auto);
  auto s = u.ctl.snapshot(u.now());
  TEST_ASSERT_EQUAL(interlock::UvMode::Auto, s.uv.mode);
  TEST_ASSERT_EQUAL(interlock::ValveMode::Auto, s.valve.mode);
}

void test_manual_boot_ignores_stored_modes() {
  FakeNvs    nvs;
  sim::Plant p;
  {
    Unit u(nvs, p, config::ControlMode::Auto);
    u.run_s(1);
    u.ctl.uvCommand(UvCmd::Auto, u.now());
    u.ctl.valveCommand(ValveCmd::Auto, u.now());
    u.run_s(1);
  }
  Unit u(nvs, p, config::ControlMode::Manual);
  u.run_s(400);
  TEST_ASSERT_FALSE(u.uv());
  TEST_ASSERT_FALSE(u.valve());
}

void test_corrupt_modes_record_boots_closed() {
  FakeNvs    nvs;
  sim::Plant p;
  nvs.data["modes"] = std::vector<uint8_t>(11, 0x77);
  Unit u(nvs, p, config::ControlMode::Auto);
  auto s = u.ctl.snapshot(u.now());
  TEST_ASSERT_EQUAL(interlock::UvMode::Off, s.uv.mode);
  TEST_ASSERT_EQUAL(interlock::ValveMode::Closed, s.valve.mode);
  // It may have held a panel hold, so only the panel turns the system on (FR-A10).
  TEST_ASSERT_TRUE(s.shutdown_held);
  TEST_ASSERT_EQUAL_STRING("panel_hold", u.ctl.uvCommand(UvCmd::On, u.now()).reason);
}

void test_lost_inputs_close_the_valve_and_latch_branch() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  u.run_s(1);
  u.ctl.uvCommand(UvCmd::On, u.now());
  u.ctl.valveCommand(ValveCmd::OpenRequest, u.now());
  u.run_s(400);
  TEST_ASSERT_TRUE(u.valve());
  // The bus goes away: the debouncer invalidates after 1 s.
  for (int i = 0; i < 25 * 10; ++i) {
    u.ms += 40;
    u.di.readFailed();
    if (u.ms % 500 < 40) u.ctl.tick(DiFrame{u.di.levels(), u.di.valid()}, u.now());
  }
  TEST_ASSERT_FALSE(u.valve());
  TEST_ASSERT_TRUE(u.ctl.interlock().latched(AlertId::ValveBranchFault));
}

void test_pump_from_di4_and_null_without_branch() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  u.run_s(1);
  TEST_ASSERT_EQUAL_INT8(0, u.ctl.snapshot(u.now()).pump_on);
  p.pump = true;
  u.run_s(1);
  TEST_ASSERT_EQUAL_INT8(1, u.ctl.snapshot(u.now()).pump_on);
  TEST_ASSERT_EQUAL_INT8(1, u.ctl.snapshot(u.now()).mains);
  p.fuse_ok = false;
  u.run_s(1);
  TEST_ASSERT_EQUAL_INT8(-1, u.ctl.snapshot(u.now()).pump_on);
}

void test_power_on_raises_no_reset_alert_but_panic_does() {
  FakeNvs    nvs;
  sim::Plant p;
  {
    Unit u(nvs, p);
    TEST_ASSERT_FALSE(u.reg.listed(AlertId::UnexpectedReset));
  }
  Unit u(nvs, p, config::ControlMode::Manual, BootReason::Panic);
  TEST_ASSERT_TRUE(u.reg.listed(AlertId::UnexpectedReset));
}

void test_config_reset_report_raises_alert() {
  FakeNvs               nvs;
  config::Config        cfg;
  alerts::AlertRegistry reg;
  Controller            ctl(cfg, nvs, reg);
  storage::LoadReport   rep{};
  rep.warn = true;
  std::strcpy(rep.reason, "Config reset: schema 9 unknown");
  ctl.begin(BootReason::PowerOn, rep, clock::Now{0, kT0});
  TEST_ASSERT_TRUE(reg.listed(AlertId::ConfigReset));
}

void test_confirm_guard_rules() {
  ui::ConfirmGuard g;
  // C does nothing without a latch.
  TEST_ASSERT_EQUAL(ui::Action::None, g.press(ui::Button::C, 0, false, false));
  TEST_ASSERT_EQUAL(ui::Action::None, g.armed());
  // B arms shutdown; another button cancels.
  g.press(ui::Button::B, 0, false, false);
  TEST_ASSERT_EQUAL(ui::Action::Shutdown, g.armed());
  TEST_ASSERT_EQUAL(ui::Action::None, g.press(ui::Button::C, 100, false, true));
  TEST_ASSERT_EQUAL(ui::Action::None, g.armed());
  // B twice in the window: shutdown; while held, B twice enables.
  g.press(ui::Button::B, 1000, false, false);
  TEST_ASSERT_EQUAL(ui::Action::Shutdown, g.press(ui::Button::B, 2000, false, false));
  g.press(ui::Button::B, 3000, true, false);
  TEST_ASSERT_EQUAL(ui::Action::Enable, g.press(ui::Button::B, 3500, true, false));
  // The window is exclusive of its end.
  g.press(ui::Button::C, 10000, false, true);
  TEST_ASSERT_EQUAL(ui::Action::None,
                    g.press(ui::Button::C, 10000 + ui::kConfirmWindowMs, false, true));
}

void test_sim_plant_model() {
  sim::Plant          p;
  interlock::Outputs  off{false, false};
  interlock::Outputs  uv{true, false};
  interlock::Outputs  open{true, true};
  uint8_t raw = p.inputs(off, 0);
  TEST_ASSERT_TRUE(raw & controller::kDiBranch);
  TEST_ASSERT_TRUE(raw & controller::kDiNotReady);
  TEST_ASSERT_TRUE(raw & controller::kDiMains);
  p.inputs(uv, 10);
  TEST_ASSERT_TRUE(p.inputs(uv, 69) & controller::kDiNotReady);
  TEST_ASSERT_FALSE(p.inputs(uv, 70) & controller::kDiNotReady);
  TEST_ASSERT_TRUE(p.inputs(open, 71) & controller::kDiV12);
  p.valve_wire_ok = false;
  TEST_ASSERT_FALSE(p.inputs(open, 72) & controller::kDiV12);
  p.fuse_ok = false;
  TEST_ASSERT_EQUAL_HEX8(controller::kDiMains, p.inputs(open, 73));
}

// FR-V10, FW-22: a console reboot or OTA restart waits for the valve's minimum open time.
void test_restart_waits_for_min_open() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  u.run_s(1);
  TEST_ASSERT_FALSE(u.ctl.restartDue(u.now()));  // not asked for
  TEST_ASSERT_EQUAL_INT32(-1, u.ctl.snapshot(u.now()).restart_s);
  u.ctl.uvCommand(UvCmd::On, u.now());
  u.ctl.valveCommand(ValveCmd::OpenRequest, u.now());
  for (int i = 0; i < 25 * 500 && !u.valve(); ++i) u.step();
  TEST_ASSERT_TRUE(u.valve());
  u.run_s(10);
  const uint32_t wait = u.ctl.requestRestart(u.now());
  TEST_ASSERT_UINT32_WITHIN(2, 50, wait);
  TEST_ASSERT_EQUAL_INT32(wait, u.ctl.snapshot(u.now()).restart_s);
  u.run_s(wait - 2);
  TEST_ASSERT_FALSE(u.ctl.restartDue(u.now()));
  TEST_ASSERT_TRUE(u.valve());
  u.run_s(3);
  TEST_ASSERT_TRUE(u.ctl.restartDue(u.now()));
}

void test_restart_is_immediate_with_the_valve_closed() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  TEST_ASSERT_EQUAL_UINT32(0, u.ctl.requestRestart(u.now()));  // even before inputs settle
  TEST_ASSERT_TRUE(u.ctl.restartDue(u.now()));
}

void test_protective_close_releases_a_held_restart() {
  FakeNvs    nvs;
  sim::Plant p;
  Unit       u(nvs, p);
  u.run_s(1);
  u.ctl.uvCommand(UvCmd::On, u.now());
  u.ctl.valveCommand(ValveCmd::OpenRequest, u.now());
  for (int i = 0; i < 25 * 500 && !u.valve(); ++i) u.step();
  u.run_s(5);
  TEST_ASSERT_TRUE(u.ctl.requestRestart(u.now()) > 0);
  u.ctl.panelShutdown(u.now());
  TEST_ASSERT_TRUE(u.ctl.restartDue(u.now()));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_relays_off_until_inputs_settle);
  RUN_TEST(test_happy_path_opens_valve);
  RUN_TEST(test_scripted_uv_fault_latches_holds_across_reboot_and_clears_only_from_button);
  RUN_TEST(test_modes_persist_across_reboot_in_auto);
  RUN_TEST(test_manual_boot_ignores_stored_modes);
  RUN_TEST(test_corrupt_modes_record_boots_closed);
  RUN_TEST(test_lost_inputs_close_the_valve_and_latch_branch);
  RUN_TEST(test_pump_from_di4_and_null_without_branch);
  RUN_TEST(test_power_on_raises_no_reset_alert_but_panic_does);
  RUN_TEST(test_config_reset_report_raises_alert);
  RUN_TEST(test_confirm_guard_rules);
  RUN_TEST(test_sim_plant_model);
  RUN_TEST(test_restart_waits_for_min_open);
  RUN_TEST(test_restart_is_immediate_with_the_valve_closed);
  RUN_TEST(test_protective_close_releases_a_held_restart);
  return UNITY_END();
}

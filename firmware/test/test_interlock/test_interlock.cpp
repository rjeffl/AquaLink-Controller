// SPDX-License-Identifier: MIT
//
// FW-03: the UV and valve interlock (PRD §5.4, §5.5; contract §4.0–§4.2), on the host.
// SAFETY-CRITICAL. Every fault, every exclusion, branch loss, reboot with a stored latch,
// the rule that no command clears a safety latch, and that `manual` never opens the valve
// without a request.
//
// The tests drive a simulated plant: a Viqua that's ready `warm_s` after power-on if its
// lamp is good, the series contact, the valve's 12 V sense and the branch fuse. Inputs
// for each tick come from the previous tick's outputs, as on the device.

#include <unity.h>

#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/interlock.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using namespace aqualink::interlock;
using alerts::AlertId;
using config::ControlMode;
using config::Key;

namespace {

constexpr int64_t kT0 = 1765000000;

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

struct Plant {
  bool     lamp_ok       = true;   // Viqua reaches ready
  uint32_t warm_s        = 120;    // Viqua warm-up
  bool     nc_open       = false;  // NC wire broken: DI 2 reads ready always
  bool     fuse_ok       = true;   // valve branch fuse
  bool     contact_stuck = false;  // Viqua NO contact: 12 V past an unlit lamp (FR-UV9)
  bool     valve_wire_ok = true;   // wiring from Relay 1 to the valve
  bool     mains_loss    = false;
  int      di2_lag_s     = 0;      // DI 2 reads "ready" this long after the branch returns

  bool     uv_was_on   = false;
  uint32_t uv_on_at    = 0;
  bool     fuse_was_ok = true;
  uint32_t fuse_back_at = 0;

  Inputs inputs(const Outputs& o, uint32_t t) {
    if (o.uv_power && !uv_was_on) uv_on_at = t;
    uv_was_on = o.uv_power;
    if (fuse_ok && !fuse_was_ok) fuse_back_at = t;
    fuse_was_ok = fuse_ok;

    Inputs in{};
    in.branch   = fuse_ok;
    in.mains_loss = mains_loss;
    const bool ready = o.uv_power && lamp_ok && t - uv_on_at >= warm_s;
    if (!fuse_ok) {
      in.v12       = false;
      in.not_ready = false;  // dead NC: the opto is off, which reads "ready"
      return in;
    }
    const bool lagging = di2_lag_s > 0 && t - fuse_back_at < static_cast<uint32_t>(di2_lag_s);
    in.not_ready       = nc_open || lagging ? false : !ready;
    in.v12             = o.valve_relay && (ready || contact_stuck) && valve_wire_ok;
    return in;
  }
};

struct Rig {
  FakeNvs                nvs;
  config::Config         cfg;
  storage::LatchStore    store{nvs};
  alerts::AlertRegistry  reg;
  Interlock              ilk{cfg, store, reg};
  Plant                  plant;
  uint32_t               t = 0;

  explicit Rig(ControlMode m = ControlMode::Manual) { cfg.setControlMode(m); }

  Now  now() const { return Now{t, kT0 + t, t * 1000}; }
  void boot(PersistedModes m = {}) { ilk.begin(m, now()); }
  void step() { ilk.tick(plant.inputs(ilk.outputs(), t), now()); }
  void run(uint32_t s) {
    for (uint32_t i = 0; i < s; ++i) {
      ++t;
      step();
    }
  }
  // Runs until pred holds; returns the time it first held, or fails.
  uint32_t until(const std::function<bool()>& pred, uint32_t max_s) {
    for (uint32_t i = 0; i < max_s; ++i) {
      ++t;
      step();
      if (pred()) return t;
    }
    TEST_FAIL_MESSAGE("condition never held");
    return 0;
  }
  bool uv() const { return ilk.outputs().uv_power; }
  bool valve() const { return ilk.outputs().valve_relay; }
  UvView    uvv() const { return ilk.uvView(now()); }
  ValveView vv() const { return ilk.valveView(now()); }

  // Happy path: UV on and an open request (manual) or auto (auto), until the valve opens.
  void openManually() {
    ilk.uvCommand(UvCmd::On, now());
    ilk.valveCommand(cfg.controlMode() == ControlMode::Manual ? ValveCmd::OpenRequest
                                                              : ValveCmd::Auto,
                     now());
    until([&] { return valve(); }, 1000);
    run(1);
  }
};

const AlertId kLatches[] = {AlertId::UvFault, AlertId::UvSenseFault, AlertId::ValveCircuitFault,
                            AlertId::ValveBranchFault, AlertId::InterlockFault};

bool stored(Rig& r, AlertId id) {
  storage::LatchStore fresh(r.nvs);
  fresh.load();
  return fresh.isSet(id);
}

}  // namespace

void setUp() {}
void tearDown() {}

// =========================================================================================
// Boot (FR-V4, FR-UV7, contract §4.0)
// =========================================================================================

void test_boot_starts_closed_and_unpowered() {
  Rig r;
  r.boot({UvMode::On, ValveMode::Auto});
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.uvv().off_reason == UvOffReason::Boot);
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Boot);
}

void test_manual_boot_waits_for_commands_whatever_was_stored() {
  Rig r(ControlMode::Manual);
  r.boot({UvMode::Auto, ValveMode::Auto});
  TEST_ASSERT_TRUE(r.uvv().mode == UvMode::Off);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Closed);
  r.run(3600);
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Boot);
  TEST_ASSERT_FALSE(r.ilk.anyLatch());
  // The boot change of mode is reported for persisting.
  TEST_ASSERT_TRUE(r.ilk.modesRevision() > 0);
}

void test_auto_boot_restores_after_min_off_and_ready() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Auto, ValveMode::Auto});
  uint32_t on = r.until([&] { return r.uv(); }, 1000);
  TEST_ASSERT_EQUAL_UINT32(300, on);  // uv_min_off_s from boot
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Warming);
  uint32_t open = r.until([&] { return r.valve(); }, 1000);
  TEST_ASSERT_TRUE(open >= on + r.plant.warm_s);
  r.run(1);
  TEST_ASSERT_TRUE(r.vv().state == ValveState::Open);
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Ready);
}

void test_auto_boot_with_stored_off_and_closed_stays_off() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Off, ValveMode::Closed});
  r.run(2000);
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Command);
}

void test_boot_with_stored_latch_keeps_valve_closed() {
  for (AlertId id : kLatches) {
    Rig r(ControlMode::Auto);
    {
      storage::LatchStore pre(r.nvs);
      pre.load();
      pre.set(id, kT0 - 3600);
    }
    r.boot({UvMode::Auto, ValveMode::Auto});
    TEST_ASSERT_TRUE(r.ilk.latched(id));
    TEST_ASSERT_TRUE(r.reg.listed(id));
    alerts::AlertRecord rec{};
    r.reg.snapshot(&rec, 1);
    TEST_ASSERT_EQUAL_INT64(kT0 - 3600, rec.raised_unix_s);
    r.run(3000);  // healthy plant: UV runs, valve never opens
    TEST_ASSERT_FALSE_MESSAGE(r.valve(), alerts::info(id).wire_id);
    // The panel clear is the way out.
    r.ilk.panelClear(r.now());
    r.until([&] { return r.valve(); }, 100);
  }
}

void test_boot_with_unreadable_latch_record_latches_everything() {
  Rig r(ControlMode::Auto);
  r.nvs.data["latch"] = {1, 2, 3};
  r.boot({UvMode::Auto, ValveMode::Auto});
  for (AlertId id : kLatches) TEST_ASSERT_TRUE(r.ilk.latched(id));
  r.run(2000);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.reg.rollup() == alerts::Rollup::Fault);
}

void test_latch_survives_reboot() {
  FakeNvs saved;
  {
    Rig r;
    r.boot();
    r.openManually();
    r.plant.lamp_ok = false;
    r.until([&] { return r.ilk.latched(AlertId::UvFault); }, 10);
    saved = r.nvs;
  }
  Rig r2(ControlMode::Auto);
  r2.nvs = saved;
  r2.boot({UvMode::Auto, ValveMode::Auto});
  TEST_ASSERT_TRUE(r2.ilk.latched(AlertId::UvFault));
  TEST_ASSERT_TRUE(r2.uvv().state == UvState::Fault);
  r2.run(2000);
  TEST_ASSERT_FALSE(r2.valve());
}

// =========================================================================================
// UV: warm-up, minimum times, FR-UV6, FR-UV8
// =========================================================================================

void test_uv_on_waits_min_off_then_warms() {
  Rig r;
  r.boot();
  r.run(10);
  CmdResult c = r.ilk.uvCommand(UvCmd::On, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Deferred);
  TEST_ASSERT_EQUAL_STRING("uv_min_off_time", c.reason);
  TEST_ASSERT_TRUE(r.uvv().pending == Pending::On);
  TEST_ASSERT_EQUAL_INT32(290, r.uvv().pending_s);
  uint32_t on = r.until([&] { return r.uv(); }, 400);
  TEST_ASSERT_EQUAL_UINT32(300, on);
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Warming);
  TEST_ASSERT_EQUAL_INT32(300, r.uvv().warmup_remaining_s);
  r.until([&] { return r.uvv().state == UvState::Ready; }, 200);
  TEST_ASSERT_EQUAL_INT32(-1, r.uvv().warmup_remaining_s);
  TEST_ASSERT_FALSE(r.ilk.anyLatch());
}

void test_uv_on_accepted_when_off_long_enough() {
  Rig r;
  r.boot();
  r.run(400);
  CmdResult c = r.ilk.uvCommand(UvCmd::On, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Accepted);
  TEST_ASSERT_TRUE(r.uv());
  TEST_ASSERT_TRUE(r.ilk.uvCommand(UvCmd::On, r.now()).result == Result::Ignored);
}

void test_uv_off_waits_min_on() {
  Rig r;
  r.boot();
  r.run(400);
  r.ilk.uvCommand(UvCmd::On, r.now());
  uint32_t on = r.t;
  r.run(100);
  CmdResult c = r.ilk.uvCommand(UvCmd::Off, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Deferred);
  TEST_ASSERT_TRUE(r.uvv().pending == Pending::Off);
  uint32_t off = r.until([&] { return !r.uv(); }, 1000);
  TEST_ASSERT_EQUAL_UINT32(on + 900, off);
  TEST_ASSERT_TRUE(r.uvv().off_reason == UvOffReason::Command);
}

void test_later_command_replaces_deferred_one() {
  Rig r;
  r.boot();
  r.run(10);
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.run(10);
  TEST_ASSERT_TRUE(r.ilk.uvCommand(UvCmd::Off, r.now()).result == Result::Accepted);
  r.run(1000);
  TEST_ASSERT_FALSE(r.uv());
}

void test_uv_auto_rejected_in_manual() {
  Rig r;
  r.boot();
  CmdResult c = r.ilk.uvCommand(UvCmd::Auto, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("control_mode", c.reason);
}

void test_uv_on_means_auto_in_auto_mode() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Off, ValveMode::Closed});
  r.ilk.uvCommand(UvCmd::On, r.now());
  TEST_ASSERT_TRUE(r.uvv().mode == UvMode::Auto);
}

void test_warmup_timeout_latches_uv_fault() {
  Rig r;
  r.boot();
  r.plant.lamp_ok = false;
  r.run(400);
  r.ilk.uvCommand(UvCmd::On, r.now());
  uint32_t on = r.t;
  r.run(299);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvFault));  // FR-UV6 exclusion: warming
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Warming);
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::UvFault); }, 10);
  TEST_ASSERT_EQUAL_UINT32(on + 300, at);
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Fault);
  TEST_ASSERT_TRUE(r.uvv().fault_latched);
  TEST_ASSERT_TRUE(r.uv());  // UV may keep running
  TEST_ASSERT_TRUE(stored(r, AlertId::UvFault));
  TEST_ASSERT_TRUE(r.reg.listed(AlertId::UvFault));
}

void test_ready_lost_after_warmup_latches_and_closes_same_tick() {
  Rig r;
  r.boot();
  r.openManually();
  TEST_ASSERT_TRUE(r.valve());
  r.plant.lamp_ok = false;
  r.run(1);  // the tick that sees DI 2 not ready
  TEST_ASSERT_TRUE(r.ilk.latched(AlertId::UvFault));
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::ValveCircuitFault));  // distinct (R-LEGACY-3)
}

void test_no_uv_fault_while_uv_off() {
  // FR-UV6 exclusion: UV commanded off, not-ready is expected.
  Rig r;
  r.boot();
  r.openManually();
  r.run(1000);
  r.ilk.valveCommand(ValveCmd::Closed, r.now());
  r.ilk.uvCommand(UvCmd::Off, r.now());
  r.run(5000);
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.ilk.anyLatch());
}

void test_uv_sense_fault_at_boot() {
  Rig r;
  r.plant.nc_open = true;
  r.boot();
  r.run(4);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvSenseFault));
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::UvSenseFault); }, 100);
  TEST_ASSERT_EQUAL_UINT32(6, at);  // branch seen live at the first tick (1), then settle 5
  TEST_ASSERT_TRUE(r.uvv().sense_fault_latched);
  TEST_ASSERT_TRUE(stored(r, AlertId::UvSenseFault));
}

void test_uv_sense_check_runs_before_auto_power_on() {
  Rig r(ControlMode::Auto);
  r.plant.nc_open = true;
  r.boot({UvMode::Auto, ValveMode::Auto});
  r.until([&] { return r.ilk.latched(AlertId::UvSenseFault); }, 100);
  TEST_ASSERT_FALSE(r.uv());  // latched before the minimum off-time let UV on
  r.run(2000);
  TEST_ASSERT_FALSE(r.valve());
}

void test_uv_sense_fault_at_a_later_off_interval() {
  Rig r;
  r.boot();
  r.openManually();
  r.run(1000);
  r.ilk.valveCommand(ValveCmd::Closed, r.now());
  r.ilk.uvCommand(UvCmd::Off, r.now());
  r.until([&] { return !r.uv(); }, 1000);
  r.plant.nc_open = true;
  r.until([&] { return r.ilk.latched(AlertId::UvSenseFault); }, 10);
}

void test_uv_sense_waits_settle_after_uv_off() {
  // The Viqua relay drops when its power goes; DI 2 may read ready for a moment.
  Rig r;
  r.boot();
  r.run(400);
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.run(1000);
  r.ilk.uvCommand(UvCmd::Off, r.now());
  TEST_ASSERT_FALSE(r.uv());
  r.plant.nc_open = true;  // reads ready for 4 s
  r.run(4);
  r.plant.nc_open = false;
  r.run(100);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvSenseFault));
}

void test_uv_on_accepted_while_latched_valve_stays_closed() {
  Rig r;
  r.plant.nc_open = true;
  r.boot();
  r.run(10);
  TEST_ASSERT_TRUE(r.ilk.latched(AlertId::UvSenseFault));
  r.plant.nc_open = false;
  r.run(400);
  TEST_ASSERT_TRUE(r.ilk.uvCommand(UvCmd::On, r.now()).result == Result::Accepted);
  TEST_ASSERT_TRUE(r.uv());
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("interlock: uv_fault", c.reason);
  r.run(1000);
  TEST_ASSERT_FALSE(r.valve());
}

// =========================================================================================
// Valve: manual one-shot, auto, dwell, commands
// =========================================================================================

void test_manual_never_opens_without_a_request() {
  Rig r;
  r.boot();
  r.run(400);
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.run(5000);
  TEST_ASSERT_TRUE(r.uvv().state == UvState::Ready);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Boot);
  // Control-mode changes don't open it either.
  r.cfg.setControlMode(ControlMode::Auto);
  r.run(10);
  r.cfg.setControlMode(ControlMode::Manual);
  r.run(1000);
  TEST_ASSERT_FALSE(r.valve());
}

void test_open_request_rejected_with_uv_off() {
  Rig r;
  r.boot();
  r.run(400);
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("interlock: uv_not_ready", c.reason);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Closed);
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.run(2000);
  TEST_ASSERT_FALSE(r.valve());  // the rejected request isn't remembered
}

void test_open_request_deferred_through_min_off_and_warmup() {
  Rig r;
  r.boot();
  r.run(10);
  r.ilk.uvCommand(UvCmd::On, r.now());
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Deferred);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::OpenRequest);
  uint32_t open = r.until([&] { return r.valve(); }, 1000);
  TEST_ASSERT_TRUE(open > 300 + r.plant.warm_s - 1);
  r.run(1);
  TEST_ASSERT_TRUE(r.vv().state == ValveState::Open);
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::None);
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::OpenRequest, r.now()).result == Result::Ignored);
}

void test_open_request_accepted_when_ready() {
  Rig r;
  r.boot();
  r.run(400);
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.until([&] { return r.uvv().state == UvState::Ready; }, 500);
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Accepted);
  TEST_ASSERT_TRUE(r.valve());
}

void test_open_request_deferred_by_dwell() {
  Rig r;
  r.boot();
  r.openManually();
  r.run(60);  // past FR-V10's minimum open time
  r.ilk.valveCommand(ValveCmd::Closed, r.now());
  TEST_ASSERT_FALSE(r.valve());  // close is immediate
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Command);
  r.run(5);
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Deferred);
  TEST_ASSERT_EQUAL_STRING("valve_dwell", c.reason);
  TEST_ASSERT_EQUAL_INT32(25, r.vv().dwell_s);
  uint32_t closed_at = r.t - 5;
  uint32_t open      = r.until([&] { return r.valve(); }, 100);
  TEST_ASSERT_EQUAL_UINT32(closed_at + 30, open);
}

void test_any_close_cancels_the_request() {
  // Each protective close, then the cause goes away: the valve stays closed until asked.
  enum Cause { kLampFault, kMainsLoss, kShutdown, kBranchBlip, kUvOff };
  for (int cause = kLampFault; cause <= kUvOff; ++cause) {
    Rig r;
    r.boot();
    r.openManually();
    switch (cause) {
      case kLampFault:
        r.plant.lamp_ok = false;
        r.run(2);
        r.plant.lamp_ok = true;
        r.ilk.panelClear(r.now());
        break;
      case kMainsLoss:
        r.plant.mains_loss = true;
        r.run(2);
        r.plant.mains_loss = false;
        break;
      case kShutdown:
        r.ilk.panelShutdown(r.now());
        r.run(2);
        r.ilk.valveCommand(ValveCmd::Closed, r.now());  // clears nothing: still held
        TEST_ASSERT_TRUE(r.ilk.shutdownHeld());
        break;
      case kBranchBlip:
        r.plant.fuse_ok = false;
        r.run(2);  // shorter than the debounce: no latch
        r.plant.fuse_ok = true;
        TEST_ASSERT_FALSE(r.ilk.latched(AlertId::ValveBranchFault));
        break;
      case kUvOff:
        r.run(1000);
        r.ilk.uvCommand(UvCmd::Off, r.now());
        r.run(2);
        r.ilk.uvCommand(UvCmd::On, r.now());
        break;
    }
    TEST_ASSERT_FALSE(r.valve());
    r.run(3000);
    char msg[16];
    std::snprintf(msg, sizeof msg, "cause %d", cause);
    TEST_ASSERT_FALSE_MESSAGE(r.valve(), msg);
    TEST_ASSERT_TRUE_MESSAGE(r.vv().mode == ValveMode::Closed, msg);
  }
}

void test_closed_command_and_reason() {
  Rig r;
  r.boot();
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Accepted);
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Command);
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Ignored);
}

void test_valve_auto_rejected_in_manual() {
  Rig r;
  r.boot();
  CmdResult c = r.ilk.valveCommand(ValveCmd::Auto, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("control_mode", c.reason);
}

void test_auto_mode_reopens_when_cause_clears() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Auto, ValveMode::Auto});
  r.until([&] { return r.valve(); }, 1000);
  r.plant.fuse_ok = false;
  r.run(2);
  TEST_ASSERT_FALSE(r.valve());
  r.plant.fuse_ok = true;
  uint32_t back = r.t;
  uint32_t open = r.until([&] { return r.valve(); }, 200);
  TEST_ASSERT_TRUE(open >= back + 5);  // branch settle before DI 2 is trusted
}

void test_auto_open_request_answers_now() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Off, ValveMode::Closed});
  CmdResult c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("interlock: uv_not_ready", c.reason);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Closed);  // a rejected request changes nothing
  r.ilk.uvCommand(UvCmd::Auto, r.now());
  r.until([&] { return r.uvv().state == UvState::Ready; }, 1000);
  c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Accepted);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Auto);
}

void test_control_mode_change_changes_nothing_physical() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Auto, ValveMode::Auto});
  r.until([&] { return r.valve(); }, 1000);
  r.cfg.setControlMode(ControlMode::Manual);
  r.run(1);
  TEST_ASSERT_TRUE(r.valve());
  TEST_ASSERT_TRUE(r.uv());
  TEST_ASSERT_TRUE(r.uvv().mode == UvMode::On);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::OpenRequest);
  // Now one-shot: a mains-loss shutdown ends it, and nothing reopens after.
  r.plant.mains_loss = true;
  r.run(2);
  r.plant.mains_loss = false;
  r.run(3000);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_TRUE(r.uvv().mode == UvMode::Off);
}

// =========================================================================================
// Mains-loss and panel shutdown
// =========================================================================================

void test_mains_loss_is_immediate_and_bypasses_min_on() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Auto, ValveMode::Auto});
  r.until([&] { return r.valve(); }, 1000);
  r.plant.mains_loss = true;
  r.run(1);
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.uvv().off_reason == UvOffReason::MainsLoss);
  TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::UvNotReady);  // first in list order
  r.plant.mains_loss = false;
  uint32_t end = r.t;
  uint32_t on  = r.until([&] { return r.uv(); }, 1000);
  TEST_ASSERT_EQUAL_UINT32(end + 300, on);  // min off from the shutdown
  r.until([&] { return r.valve(); }, 500);
}

void test_panel_shutdown_and_enable_manual() {
  Rig r;
  r.boot();
  r.openManually();
  r.ilk.panelShutdown(r.now());
  TEST_ASSERT_FALSE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.uvv().off_reason == UvOffReason::PanelShutdown);
  // What the panel turned off, a command can't turn on (FR-A10).
  CmdResult c = r.ilk.uvCommand(UvCmd::On, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("panel_hold", c.reason);
  c = r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  TEST_ASSERT_TRUE(c.result == Result::Rejected);
  r.run(2000);
  TEST_ASSERT_FALSE(r.uv());
  // Enable: UV on and a one-shot open request.
  r.ilk.panelEnable(r.now());
  TEST_ASSERT_TRUE(r.uv());
  r.until([&] { return r.valve(); }, 500);
}

void test_panel_shutdown_and_enable_auto() {
  Rig r(ControlMode::Auto);
  r.boot({UvMode::Off, ValveMode::Closed});
  r.run(400);
  r.ilk.panelShutdown(r.now());
  r.run(100);
  r.ilk.panelEnable(r.now());
  TEST_ASSERT_TRUE(r.uvv().mode == UvMode::Auto);
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Auto);
  r.until([&] { return r.valve(); }, 1000);
}

void test_panel_enable_with_latch_keeps_valve_closed() {
  Rig r;
  r.plant.nc_open = true;
  r.boot();
  r.run(10);
  r.plant.nc_open = false;
  r.run(400);
  r.ilk.panelEnable(r.now());
  r.run(1000);
  TEST_ASSERT_TRUE(r.uv());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Closed);
}

// =========================================================================================
// Valve circuit fault (FR-V7, R-LEGACY-3)
// =========================================================================================

void test_valve_circuit_fault_after_debounce() {
  Rig r;
  r.boot();
  r.openManually();
  r.plant.valve_wire_ok = false;
  r.run(1);
  uint32_t lost = r.t;
  r.run(3);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::ValveCircuitFault));
  TEST_ASSERT_TRUE(r.valve());
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::ValveCircuitFault); }, 10);
  TEST_ASSERT_EQUAL_UINT32(lost + 5, at);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_TRUE(r.vv().state == ValveState::Fault);
  TEST_ASSERT_TRUE(r.vv().circuit_fault_latched);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvFault));
  TEST_ASSERT_TRUE(stored(r, AlertId::ValveCircuitFault));
}

void test_short_12v_dropout_does_not_latch() {
  Rig r;
  r.boot();
  r.openManually();
  r.plant.valve_wire_ok = false;
  r.run(4);
  r.plant.valve_wire_ok = true;
  r.run(100);
  TEST_ASSERT_FALSE(r.ilk.anyLatch());
  TEST_ASSERT_TRUE(r.valve());
}

// =========================================================================================
// Valve-branch loss (FR-V8)
// =========================================================================================

void test_branch_loss_latches_and_suppresses_v7_and_uv8() {
  Rig r;
  r.boot();
  r.openManually();
  r.plant.fuse_ok = false;
  r.run(1);
  TEST_ASSERT_FALSE(r.valve());  // closed at once
  TEST_ASSERT_EQUAL_INT8(-1, r.uvv().ready);
  TEST_ASSERT_EQUAL_INT8(-1, r.vv().v12);
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::ValveBranchFault); }, 10);
  TEST_ASSERT_EQUAL_UINT32(r.t, at);
  // UV off with a dead branch: DI 2 reads "ready", which mustn't latch FR-UV8.
  r.run(1000);
  r.ilk.uvCommand(UvCmd::Off, r.now());
  r.run(1000);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvSenseFault));
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::ValveCircuitFault));
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvFault));
  TEST_ASSERT_TRUE(r.vv().state == ValveState::Fault);
  TEST_ASSERT_TRUE(stored(r, AlertId::ValveBranchFault));
}

void test_branch_dead_at_boot_latches() {
  Rig r(ControlMode::Auto);
  r.plant.fuse_ok = false;
  r.boot({UvMode::Auto, ValveMode::Auto});
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::ValveBranchFault); }, 20);
  TEST_ASSERT_EQUAL_UINT32(6, at);  // first tick at 1, debounce 5
  r.run(2000);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvSenseFault));
}

void test_branch_return_lag_does_not_fake_uv_sense() {
  Rig r;
  r.boot();
  r.run(10);
  r.plant.fuse_ok = false;
  r.run(10);
  TEST_ASSERT_TRUE(r.ilk.latched(AlertId::ValveBranchFault));
  r.plant.di2_lag_s = 3;  // DI 2 still reads dead for 3 s after DI 5 is live
  r.plant.fuse_ok   = true;
  r.run(100);
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::UvSenseFault));
}

void test_clear_with_branch_still_dead_relatches_as_new_record() {
  Rig r;
  r.boot();
  r.plant.fuse_ok = false;
  r.until([&] { return r.ilk.latched(AlertId::ValveBranchFault); }, 20);
  uint32_t n = r.reg.notifySeq();
  r.ilk.panelClear(r.now());
  TEST_ASSERT_FALSE(r.ilk.latched(AlertId::ValveBranchFault));
  TEST_ASSERT_FALSE(r.reg.listed(AlertId::ValveBranchFault));
  TEST_ASSERT_FALSE(stored(r, AlertId::ValveBranchFault));
  uint32_t cleared = r.t;
  uint32_t at = r.until([&] { return r.ilk.latched(AlertId::ValveBranchFault); }, 20);
  TEST_ASSERT_EQUAL_UINT32(cleared + 6, at);
  TEST_ASSERT_EQUAL_UINT32(n + 1, r.reg.notifySeq());
}

// =========================================================================================
// Latch clearing: panel only (FR-A6, FR-UI3)
// =========================================================================================

void latch_one(Rig& r, AlertId id) {
  r.boot();
  switch (id) {
    case AlertId::UvFault:
      r.openManually();
      r.plant.lamp_ok = false;
      r.run(1);
      r.plant.lamp_ok = true;
      break;
    case AlertId::UvSenseFault:
      r.plant.nc_open = true;
      r.run(10);
      r.plant.nc_open = false;
      break;
    case AlertId::ValveCircuitFault:
      r.openManually();
      r.plant.valve_wire_ok = false;
      r.run(10);
      r.plant.valve_wire_ok = true;
      break;
    case AlertId::InterlockFault:
      r.openManually();
      r.run(1000);
      r.plant.contact_stuck = true;
      r.ilk.uvCommand(UvCmd::Off, r.now());
      r.run(15);
      r.plant.contact_stuck = false;
      break;
    default:
      r.plant.fuse_ok = false;
      r.run(10);
      r.plant.fuse_ok = true;
      break;
  }
  r.run(10);
  TEST_ASSERT_TRUE_MESSAGE(r.ilk.latched(id), alerts::info(id).wire_id);
}

void test_no_command_clears_a_latch() {
  for (AlertId id : kLatches) {
    for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
      Rig r(m);
      latch_one(r, id);
      for (int rep = 0; rep < 3; ++rep) {
        for (UvCmd c : {UvCmd::On, UvCmd::Off, UvCmd::Auto}) r.ilk.uvCommand(c, r.now());
        for (ValveCmd c : {ValveCmd::OpenRequest, ValveCmd::Auto, ValveCmd::Closed})
          r.ilk.valveCommand(c, r.now());
        for (SystemCmd c : {SystemCmd::On, SystemCmd::Off}) {
          for (Source s : {Source::Remote, Source::Panel}) r.ilk.systemCommand(c, r.now(), s);
        }
        TEST_ASSERT_TRUE(r.reg.ack(id, alerts::AckSource::Remote, r.now()) ==
                         alerts::AckResult::RequiresPanel);
        r.reg.ackAllInfo(alerts::AckSource::Remote, r.now());
        r.ilk.panelShutdown(r.now());
        r.ilk.panelEnable(r.now());
        r.run(500);
      }
      TEST_ASSERT_TRUE_MESSAGE(r.ilk.latched(id), alerts::info(id).wire_id);
      TEST_ASSERT_TRUE(r.reg.listed(id));
      TEST_ASSERT_TRUE(stored(r, id));
      TEST_ASSERT_FALSE(r.valve());
    }
  }
}

void test_panel_clear_clears_every_latch_and_persists() {
  for (AlertId id : kLatches) {
    Rig r;
    latch_one(r, id);
    r.ilk.panelClear(r.now());
    TEST_ASSERT_FALSE(r.ilk.anyLatch());
    TEST_ASSERT_FALSE(r.reg.listed(id));
    TEST_ASSERT_FALSE(stored(r, id));
    r.run(100);  // the cause is gone: no re-latch
    TEST_ASSERT_FALSE_MESSAGE(r.ilk.anyLatch(), alerts::info(id).wire_id);
  }
}

void test_clear_with_uv_still_failed_relatches() {
  Rig r;
  r.boot();
  r.openManually();
  r.plant.lamp_ok = false;
  r.run(2);
  r.ilk.panelClear(r.now());
  r.run(1);
  TEST_ASSERT_TRUE(r.ilk.latched(AlertId::UvFault));
  TEST_ASSERT_TRUE(r.reg.listed(AlertId::UvFault));
}

// =========================================================================================
// Views
// =========================================================================================

void test_view_wire_names() {
  TEST_ASSERT_EQUAL_STRING("open_request", wire(ValveMode::OpenRequest));
  TEST_ASSERT_EQUAL_STRING("no_request", wire(ClosedReason::NoRequest));
  TEST_ASSERT_EQUAL_STRING("", wire(ClosedReason::None));
  TEST_ASSERT_EQUAL_STRING("warming", wire(UvState::Warming));
  TEST_ASSERT_EQUAL_STRING("panel_shutdown", wire(UvOffReason::PanelShutdown));
  TEST_ASSERT_EQUAL_STRING("ignored", wire(Result::Ignored));
}

void test_persisted_modes_drop_open_request() {
  Rig r;
  r.boot();
  r.openManually();
  PersistedModes m = r.ilk.persistedModes();
  TEST_ASSERT_TRUE(m.uv == UvMode::On);
  TEST_ASSERT_TRUE(m.valve == ValveMode::Closed);
}

// =========================================================================================
// Minimum open time (FR-V10) and minimum closed time (FR-V6). Task FW-22.
// =========================================================================================

const alerts::AlertRecord* unsure(Rig& r) {
  static alerts::AlertRecord recs[alerts::kAlertCount];
  const size_t n = r.reg.snapshot(recs, alerts::kAlertCount);
  for (size_t i = 0; i < n; ++i) {
    if (recs[i].id == AlertId::ValveCloseUnconfirmed) return &recs[i];
  }
  return nullptr;
}

// Opens the valve and returns the time DI 1 first showed 12 V: one tick after the relay.
uint32_t open_and_power(Rig& r) {
  r.boot(r.cfg.controlMode() == ControlMode::Auto
             ? PersistedModes{UvMode::Auto, ValveMode::Auto}
             : PersistedModes{});
  if (r.cfg.controlMode() == ControlMode::Manual) {
    r.ilk.uvCommand(UvCmd::On, r.now());
    r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  }
  const uint32_t open = r.until([&] { return r.valve(); }, 1000);
  r.run(1);
  TEST_ASSERT_TRUE(r.vv().v12 == 1);
  return open + 1;
}

void test_close_command_waits_for_min_open_at_every_second() {
  for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
    for (uint32_t at = 0; at <= 61; ++at) {
      Rig            r(m);
      const uint32_t on = open_and_power(r);
      r.run(at);
      const CmdResult c = r.ilk.valveCommand(ValveCmd::Closed, r.now());
      if (at >= 60) {
        TEST_ASSERT_TRUE(c.result == Result::Accepted);
        TEST_ASSERT_FALSE(r.valve());
      } else {
        TEST_ASSERT_TRUE(c.result == Result::Deferred);
        TEST_ASSERT_EQUAL_STRING("valve_min_open", c.reason);
        TEST_ASSERT_TRUE(r.valve());
        TEST_ASSERT_TRUE(r.vv().mode == ValveMode::Closed);
        TEST_ASSERT_TRUE(r.vv().pending_close);
        TEST_ASSERT_EQUAL_INT32(60 - at, r.vv().pending_s);
        TEST_ASSERT_EQUAL_UINT32(on + 60, r.until([&] { return !r.valve(); }, 100));
      }
      TEST_ASSERT_FALSE(r.vv().pending_close);
      TEST_ASSERT_EQUAL_INT32(-1, r.vv().pending_s);
      TEST_ASSERT_TRUE(r.vv().closed_reason == ClosedReason::Command);
      TEST_ASSERT_NULL(unsure(r));
      r.run(500);
      TEST_ASSERT_FALSE(r.valve());
    }
  }
}

void test_min_open_follows_the_setting() {
  Rig r;
  TEST_ASSERT_TRUE(r.cfg.set(Key::ValveMinOpenS, 59) != config::SetError::Ok);
  TEST_ASSERT_TRUE(r.cfg.set(Key::ValveMinOpenS, 601) != config::SetError::Ok);
  TEST_ASSERT_TRUE(r.cfg.set(Key::ValveMinOpenS, 600) == config::SetError::Ok);
  const uint32_t on = open_and_power(r);
  r.ilk.valveCommand(ValveCmd::Closed, r.now());
  TEST_ASSERT_EQUAL_UINT32(on + 600, r.until([&] { return !r.valve(); }, 700));
}

void test_close_before_di1_settles_waits_the_whole_minimum() {
  Rig r;
  r.boot();
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  const uint32_t open = r.until([&] { return r.valve(); }, 1000);
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Deferred);
  TEST_ASSERT_EQUAL_INT32(60, r.vv().pending_s);
  TEST_ASSERT_EQUAL_UINT32(open + 1 + 60, r.until([&] { return !r.valve(); }, 100));
  TEST_ASSERT_NULL(unsure(r));
}

void test_later_open_replaces_a_held_close() {
  for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
    Rig r(m);
    open_and_power(r);
    r.ilk.valveCommand(ValveCmd::Closed, r.now());
    r.run(10);
    TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::OpenRequest, r.now()).result == Result::Accepted);
    TEST_ASSERT_FALSE(r.vv().pending_close);
    r.run(500);
    TEST_ASSERT_TRUE(r.valve());
  }
}

void test_repeated_close_stays_deferred_and_does_not_restart_the_wait() {
  Rig            r;
  const uint32_t on = open_and_power(r);
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Deferred);
    r.run(5);
  }
  TEST_ASSERT_EQUAL_UINT32(on + 60, r.until([&] { return !r.valve(); }, 100));
}

void test_uv_off_waits_for_min_open() {
  for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
    Rig r(m);
    r.cfg.set(Key::UvMinOnS, 0);
    const uint32_t  on = open_and_power(r);
    const CmdResult c  = r.ilk.uvCommand(UvCmd::Off, r.now());
    TEST_ASSERT_TRUE(c.result == Result::Deferred);
    TEST_ASSERT_EQUAL_STRING("valve_min_open", c.reason);
    TEST_ASSERT_TRUE(r.uvv().pending == Pending::Off);
    TEST_ASSERT_EQUAL_INT32(60, r.uvv().pending_s);
    const uint32_t off = r.until([&] { return !r.uv(); }, 100);
    TEST_ASSERT_EQUAL_UINT32(on + 60, off);
    TEST_ASSERT_TRUE(r.ilk.testing());  // FR-UV9: Relay 1 stays for the test
    r.run(1);
    TEST_ASSERT_FALSE(r.valve());
    TEST_ASSERT_TRUE(r.ilk.lastTest().result == TestResult::Passed);
    TEST_ASSERT_NULL(unsure(r));
    r.run(10);
    TEST_ASSERT_FALSE(r.ilk.anyLatch());
  }
}

void test_uv_off_reports_the_longer_wait() {
  Rig r;  // uv_min_on_s 900 outlasts the valve's 60
  open_and_power(r);
  TEST_ASSERT_EQUAL_STRING("uv_min_on_time", r.ilk.uvCommand(UvCmd::Off, r.now()).reason);
  TEST_ASSERT_TRUE(r.uvv().pending_s > 60);
}

// Every protective cause, at every second inside the minimum, closes on the tick that sees it.
void test_protective_closes_never_wait() {
  enum Cause { kLamp, kBranch, kMains, kShutdown, kLatchStored, kCauses };
  for (ControlMode m : {ControlMode::Manual, ControlMode::Auto}) {
    for (int cause = 0; cause < kCauses; ++cause) {
      // The tick that sees the cause is one second later, except for the panel's.
      const uint32_t last = cause == kShutdown ? 59 : 58;
      for (uint32_t at = 0; at <= last; ++at) {
        for (bool close_pending : {false, true}) {
          Rig r(m);
          open_and_power(r);
          r.run(at);
          if (close_pending) {
            r.ilk.valveCommand(ValveCmd::Closed, r.now());
            TEST_ASSERT_TRUE(r.valve());
          }
          switch (cause) {
            case kLamp:     r.plant.lamp_ok = false;    r.run(1); break;
            case kBranch:   r.plant.fuse_ok = false;    r.run(1); break;
            case kMains:    r.plant.mains_loss = true;  r.run(1); break;
            case kShutdown: r.ilk.panelShutdown(r.now());         break;  // no tick needed
            case kLatchStored:
              // The wire opens: the valve loses power now, the latch follows its debounce.
              r.plant.valve_wire_ok = false;
              r.run(1);
              TEST_ASSERT_NOT_NULL(unsure(r));
              if (!close_pending) {
                r.until([&] { return r.ilk.latched(AlertId::ValveCircuitFault); }, 10);
              }
              break;
          }
          char msg[48];
          std::snprintf(msg, sizeof msg, "cause %d at %u", cause, static_cast<unsigned>(at));
          TEST_ASSERT_FALSE_MESSAGE(r.valve(), msg);
          const alerts::AlertRecord* a = unsure(r);
          TEST_ASSERT_NOT_NULL_MESSAGE(a, msg);
          TEST_ASSERT_TRUE(a->severity == alerts::Severity::Warning);
          TEST_ASSERT_TRUE(a->active);
          TEST_ASSERT_EQUAL_UINT16_MESSAGE(1, a->count, msg);
          TEST_ASSERT_NOT_NULL(std::strstr(a->reason, "gate valve"));
        }
      }
    }
  }
}

void test_protective_close_after_the_minimum_raises_nothing() {
  Rig r;
  open_and_power(r);
  r.run(60);
  r.plant.lamp_ok = false;
  r.run(1);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_NULL(unsure(r));
}

void test_early_loss_warning_is_not_a_latch_and_resolves_after_a_full_span() {
  Rig r(ControlMode::Auto);
  open_and_power(r);
  r.run(20);
  r.plant.fuse_ok = false;
  r.run(2);
  r.plant.fuse_ok = true;
  TEST_ASSERT_NOT_NULL(unsure(r));
  TEST_ASSERT_FALSE(r.ilk.anyLatch());
  const uint32_t open = r.until([&] { return r.valve(); }, 200);  // nothing blocks the reopen
  r.run(60);
  TEST_ASSERT_TRUE(unsure(r)->active);
  r.run(1);
  TEST_ASSERT_EQUAL_UINT32(open + 61, r.t);
  TEST_ASSERT_FALSE(unsure(r)->active);
}

void test_valve_that_never_had_power_raises_no_close_warning() {
  Rig r;
  r.plant.valve_wire_ok = false;
  r.boot();
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  r.until([&] { return r.ilk.latched(AlertId::ValveCircuitFault); }, 1000);
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_NULL(unsure(r));
}

void test_close_before_di1_settles_by_a_fault_warns() {
  Rig r;
  r.boot();
  r.ilk.uvCommand(UvCmd::On, r.now());
  r.ilk.valveCommand(ValveCmd::OpenRequest, r.now());
  r.until([&] { return r.valve(); }, 1000);
  r.ilk.panelShutdown(r.now());
  TEST_ASSERT_FALSE(r.valve());
  TEST_ASSERT_NOT_NULL(unsure(r));
}

void test_lost_power_ends_the_wait() {
  // 12 V has gone, so holding the relay on charges nothing.
  Rig r;
  open_and_power(r);
  r.run(5);
  r.plant.valve_wire_ok = false;
  r.run(1);
  TEST_ASSERT_EQUAL_UINT32(0, r.ilk.openHoldLeft(r.now()));
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Accepted);
  TEST_ASSERT_FALSE(r.valve());
}

// FR-V6: the minimum closed time runs from any close, for any reason, and from boot.
void test_min_closed_runs_from_any_close() {
  enum Cause { kCommand, kBranch, kShutdown, kCauses };
  for (int cause = 0; cause < kCauses; ++cause) {
    Rig r(ControlMode::Auto);
    r.cfg.set(Key::ValveDwellS, 200);  // longer than every other wait here but UV's min off
    r.cfg.set(Key::UvMinOffS, 60);
    open_and_power(r);
    r.run(100);
    TEST_ASSERT_EQUAL_INT32(-1, r.vv().dwell_s);  // open: no wait to report
    switch (cause) {
      case kCommand:
        r.ilk.valveCommand(ValveCmd::Closed, r.now());
        break;
      case kBranch:
        r.plant.fuse_ok = false;
        r.run(1);
        r.plant.fuse_ok = true;
        break;
      case kShutdown:
        r.ilk.panelShutdown(r.now());
        break;
    }
    TEST_ASSERT_FALSE(r.valve());
    TEST_ASSERT_EQUAL_INT32(200, r.vv().dwell_s);
    const uint32_t closed = r.t;
    if (cause == kCommand) r.ilk.valveCommand(ValveCmd::Auto, r.now());
    if (cause == kShutdown) r.ilk.panelEnable(r.now());
    TEST_ASSERT_EQUAL_UINT32(closed + 200, r.until([&] { return r.valve(); }, 400));
  }
}

void test_min_closed_runs_from_boot() {
  Rig r(ControlMode::Auto);
  r.cfg.set(Key::ValveDwellS, 600);
  r.boot({UvMode::Auto, ValveMode::Auto});  // UV ready at 420
  TEST_ASSERT_EQUAL_UINT32(600, r.until([&] { return r.valve(); }, 1000));
}

void test_min_closed_never_delays_a_close() {
  Rig r;
  r.cfg.set(Key::ValveDwellS, 600);
  open_and_power(r);
  r.run(60);
  TEST_ASSERT_TRUE(r.ilk.valveCommand(ValveCmd::Closed, r.now()).result == Result::Accepted);
  TEST_ASSERT_FALSE(r.valve());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_boot_starts_closed_and_unpowered);
  RUN_TEST(test_manual_boot_waits_for_commands_whatever_was_stored);
  RUN_TEST(test_auto_boot_restores_after_min_off_and_ready);
  RUN_TEST(test_auto_boot_with_stored_off_and_closed_stays_off);
  RUN_TEST(test_boot_with_stored_latch_keeps_valve_closed);
  RUN_TEST(test_boot_with_unreadable_latch_record_latches_everything);
  RUN_TEST(test_latch_survives_reboot);
  RUN_TEST(test_uv_on_waits_min_off_then_warms);
  RUN_TEST(test_uv_on_accepted_when_off_long_enough);
  RUN_TEST(test_uv_off_waits_min_on);
  RUN_TEST(test_later_command_replaces_deferred_one);
  RUN_TEST(test_uv_auto_rejected_in_manual);
  RUN_TEST(test_uv_on_means_auto_in_auto_mode);
  RUN_TEST(test_warmup_timeout_latches_uv_fault);
  RUN_TEST(test_ready_lost_after_warmup_latches_and_closes_same_tick);
  RUN_TEST(test_no_uv_fault_while_uv_off);
  RUN_TEST(test_uv_sense_fault_at_boot);
  RUN_TEST(test_uv_sense_check_runs_before_auto_power_on);
  RUN_TEST(test_uv_sense_fault_at_a_later_off_interval);
  RUN_TEST(test_uv_sense_waits_settle_after_uv_off);
  RUN_TEST(test_uv_on_accepted_while_latched_valve_stays_closed);
  RUN_TEST(test_manual_never_opens_without_a_request);
  RUN_TEST(test_open_request_rejected_with_uv_off);
  RUN_TEST(test_open_request_deferred_through_min_off_and_warmup);
  RUN_TEST(test_open_request_accepted_when_ready);
  RUN_TEST(test_open_request_deferred_by_dwell);
  RUN_TEST(test_any_close_cancels_the_request);
  RUN_TEST(test_closed_command_and_reason);
  RUN_TEST(test_valve_auto_rejected_in_manual);
  RUN_TEST(test_auto_mode_reopens_when_cause_clears);
  RUN_TEST(test_auto_open_request_answers_now);
  RUN_TEST(test_control_mode_change_changes_nothing_physical);
  RUN_TEST(test_mains_loss_is_immediate_and_bypasses_min_on);
  RUN_TEST(test_panel_shutdown_and_enable_manual);
  RUN_TEST(test_panel_shutdown_and_enable_auto);
  RUN_TEST(test_panel_enable_with_latch_keeps_valve_closed);
  RUN_TEST(test_valve_circuit_fault_after_debounce);
  RUN_TEST(test_short_12v_dropout_does_not_latch);
  RUN_TEST(test_branch_loss_latches_and_suppresses_v7_and_uv8);
  RUN_TEST(test_branch_dead_at_boot_latches);
  RUN_TEST(test_branch_return_lag_does_not_fake_uv_sense);
  RUN_TEST(test_clear_with_branch_still_dead_relatches_as_new_record);
  RUN_TEST(test_no_command_clears_a_latch);
  RUN_TEST(test_panel_clear_clears_every_latch_and_persists);
  RUN_TEST(test_clear_with_uv_still_failed_relatches);
  RUN_TEST(test_view_wire_names);
  RUN_TEST(test_persisted_modes_drop_open_request);
  RUN_TEST(test_close_command_waits_for_min_open_at_every_second);
  RUN_TEST(test_min_open_follows_the_setting);
  RUN_TEST(test_close_before_di1_settles_waits_the_whole_minimum);
  RUN_TEST(test_later_open_replaces_a_held_close);
  RUN_TEST(test_repeated_close_stays_deferred_and_does_not_restart_the_wait);
  RUN_TEST(test_uv_off_waits_for_min_open);
  RUN_TEST(test_uv_off_reports_the_longer_wait);
  RUN_TEST(test_protective_closes_never_wait);
  RUN_TEST(test_protective_close_after_the_minimum_raises_nothing);
  RUN_TEST(test_early_loss_warning_is_not_a_latch_and_resolves_after_a_full_span);
  RUN_TEST(test_valve_that_never_had_power_raises_no_close_warning);
  RUN_TEST(test_close_before_di1_settles_by_a_fault_warns);
  RUN_TEST(test_lost_power_ends_the_wait);
  RUN_TEST(test_min_closed_runs_from_any_close);
  RUN_TEST(test_min_closed_runs_from_boot);
  RUN_TEST(test_min_closed_never_delays_a_close);
  return UNITY_END();
}

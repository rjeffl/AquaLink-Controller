// SPDX-License-Identifier: MIT
//
// FW-12: pressure inside the controller, as the io and logic tasks run it: Waveshare frames
// queued at 25 Hz and emptied by each 2 Hz tick. The `pressure` feature gates all of it, DI 4
// gives the pump state, the history is saved and reset with the rest, and no pressure input
// moves a relay.

#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/interlock.h"
#include "logic/sim_plant.h"
#include "sensors/analog.h"
#include "sensors/pressure.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using alerts::Rollup;
using config::Feature;
using config::FeatureMode;
using controller::DiFrame;
using pressure::Fault;
using pressure::Low;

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

struct Unit {
  FakeNvs                    nvs;
  config::Config             cfg;
  alerts::AlertRegistry      reg;
  controller::Controller     ctl{cfg, nvs, reg};
  debounce::Debouncer        di;
  sim::Plant                 plant;
  std::vector<analog::Frame> queue;
  uint32_t                   ms = 0, pass = 0;
  // Bus and transducers.
  bool   bus = true;
  double p1 = 50, p2 = 48, rail = 5000;
  double amps = 0;       // AI4
  bool   noise = false;  // garbage on every channel

  explicit Unit(FeatureMode m = FeatureMode::Off) {
    cfg.setFeature(Feature::Pressure, m);
    ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  }
  clock::Now now() const { return clock::Now{ms / 1000, 1800000000 + ms / 1000}; }
  void       step() {
    ms += 40;
    ++pass;
    di.sample(plant.inputs(ctl.outputs(), now().mono_s));
    if (bus) {
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = 0xFF;
      f.mv[0] = static_cast<uint16_t>((0.1 + 0.8 * p1 / 100) * rail + pass % 3);
      f.mv[1] = static_cast<uint16_t>((0.1 + 0.8 * p2 / 100) * rail + pass % 2);
      f.mv[2] = static_cast<uint16_t>(rail);
      f.mv[3] = static_cast<uint16_t>(amps * 473);
      if (noise) {
        for (int i = 0; i < 8; ++i) f.mv[i] = static_cast<uint16_t>((pass * 7919u + i * 104729u) % 11000);
      }
      queue.push_back(f);
    }
    if (ms % 500 < 40) tick();
  }
  void tick() {
    ctl.tick(DiFrame{di.levels(), di.valid()}, now());
    for (const analog::Frame& f : queue) ctl.analogFrame(f);
    queue.clear();
    ctl.featureTick(ms, now());
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) step();
  }
  void set(FeatureMode m) { ctl.setFeature(Feature::Pressure, m, now()); }
  controller::Snapshot snap() const { return ctl.snapshot(now()); }
  const alerts::AlertRecord* rec(AlertId id) {
    static alerts::AlertRecord r[alerts::kAlertCount];
    const size_t               n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return &r[i];
    }
    return nullptr;
  }
};

}  // namespace

void setUp() {}
void tearDown() {}

void test_off_does_nothing() {
  Unit u;
  u.p1 = 2;  // would be low, tripped and an alarm
  u.run_s(200);
  u.bus = false;
  u.run_s(60);
  const auto s = u.snap();
  const pressure::View none{};
  TEST_ASSERT_EQUAL_MEMORY(&none, &s.pressure, sizeof none);
  TEST_ASSERT_EQUAL(0, u.reg.listedCount());
  TEST_ASSERT_EQUAL(0, u.nvs.data.count(pressure::Pipeline::kKey));
}

void test_observe_measures_from_the_first_tick() {
  Unit u(FeatureMode::Observe);
  u.run_s(1);
  const auto s = u.snap();
  TEST_ASSERT_TRUE(s.pressure.p[0].valid);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 50, s.pressure.p[0].psi);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 48, s.pressure.p[1].psi);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 5, s.pressure.rail_v);
  TEST_ASSERT_TRUE(s.pressure.low == Low::Ok);
}

// A missing Waveshare is listed but silent at `observe`, and an alarm at `on`.
void test_missing_waveshare_by_setting() {
  Unit u;
  u.bus = false;
  u.run_s(10);
  TEST_ASSERT_NULL(u.rec(AlertId::ModbusComm));
  u.set(FeatureMode::Observe);
  u.run_s(3);
  TEST_ASSERT_TRUE(u.rec(AlertId::ModbusComm)->log_only);
  TEST_ASSERT_EQUAL(0, u.reg.notifySeq());
  TEST_ASSERT_TRUE(u.snap().rollup == Rollup::Ok);
  TEST_ASSERT_TRUE(u.snap().pressure.p[0].fault == Fault::Modbus);
  u.set(FeatureMode::On);
  u.run_s(1);
  TEST_ASSERT_EQUAL(1, u.reg.notifySeq());
  TEST_ASSERT_TRUE(u.snap().rollup == Rollup::Fault);
  u.set(FeatureMode::Off);
  TEST_ASSERT_EQUAL(0, u.reg.listedCount());
  TEST_ASSERT_FALSE(u.snap().pressure.p[0].fault == Fault::Modbus);
  // Off and on again within one tick: the fault still holds, so it's raised again.
  u.set(FeatureMode::On);
  u.run_s(3);
  u.set(FeatureMode::Off);
  u.set(FeatureMode::On);
  u.run_s(3);
  TEST_ASSERT_TRUE(u.rec(AlertId::ModbusComm)->active);
}

// FR-P9 with DI 4. A lost branch makes the pump unknown, which can't start a trip.
void test_tripped_follows_di4() {
  Unit u(FeatureMode::On);
  u.p1 = u.p2  = 5;
  u.plant.pump = true;
  u.run_s(90);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Alarm);
  TEST_ASSERT_TRUE(u.snap().pressure.draw);
  u.plant.fuse_ok = false;
  u.run_s(90);
  TEST_ASSERT_EQUAL(-1, u.snap().pump_on);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Alarm);
  u.plant.fuse_ok = true;
  u.plant.pump    = false;
  u.run_s(50);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Alarm);
  u.run_s(15);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Tripped);
  TEST_ASSERT_TRUE(u.rec(AlertId::PressureSwitchTripped)->active);
  u.plant.pump = true;
  u.run_s(2);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Alarm);
}

// Each way out of running saves the auto-zero history, and the data reset clears it (FR-C9).
void test_history_is_saved_and_reset() {
  for (int how = 0; how < 3; ++how) {
    Unit u(FeatureMode::Observe);
    u.run_s(200);
    TEST_ASSERT_EQUAL(1, u.snap().pressure.offsets);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 2, u.snap().pressure.dp_offset);
    u.plant.pump = true;
    u.run_s(5);
    u.plant.pump = false;
    u.run_s(200);  // a second, which waits for the hourly write
    TEST_ASSERT_EQUAL(2, u.snap().pressure.offsets);
    if (how == 0) TEST_ASSERT_TRUE(u.ctl.flush(u.now()));
    if (how == 1) u.set(FeatureMode::Off);
    if (how == 2) TEST_ASSERT_TRUE(u.ctl.benchDataReset(u.now()));
    Unit next(FeatureMode::Observe);
    next.nvs.data = u.nvs.data;
    next.ctl.begin(controller::BootReason::Software, storage::LoadReport{}, next.now());
    TEST_ASSERT_EQUAL(how == 2 ? 0 : 2, next.snap().pressure.offsets);
  }
}

// The same plant three times: pressure off, at `on` with a healthy system, and at `on` with
// every pressure fault in turn. Through an opening, a UV fault, a clear and a panel shutdown,
// the relays, modes, states and latches agree at every pass.
void test_no_pressure_input_moves_a_relay() {
  Unit u[3];
  u[1].set(FeatureMode::On);
  u[2].set(FeatureMode::On);
  bool opened = false, latched = false;
  for (uint32_t i = 0; i < 25 * 1800; ++i) {
    const uint32_t s = i / 25;
    Unit&          b = u[2];  // the bad one
    const uint32_t k = s / 20 % 6;
    b.noise = k == 1;
    b.bus   = k != 2;
    b.rail  = k == 3 ? 3000 : 5000;
    b.p1    = k == 4 ? 3 : k == 5 ? -10 : 50;
    for (Unit& x : u) {
      if (i == 25 * 2) x.ctl.uvCommand(interlock::UvCmd::On, x.now());
      if (i == 25 * 3) x.ctl.valveCommand(interlock::ValveCmd::OpenRequest, x.now());
      if (i % (25 * 130) == 0) x.ctl.ackAllInfo(alerts::AckSource::Remote, x.now());
      x.plant.pump    = s % 150 < 60;
      x.plant.lamp_ok = s < 900 || s > 950;
      if (i == 25 * 1000) x.ctl.panelClear(x.now());
      if (i == 25 * 1001) x.ctl.valveCommand(interlock::ValveCmd::OpenRequest, x.now());
      if (i == 25 * 1600) x.ctl.panelShutdown(x.now());
      x.step();
    }
    opened          = opened || u[0].ctl.outputs().valve_relay;
    latched         = latched || u[0].ctl.interlock().anyLatch();
    const auto a    = u[0].snap();
    for (int n = 1; n < 3; ++n) {
      const auto c = u[n].snap();
      TEST_ASSERT_EQUAL(u[0].ctl.drive().safety.valve_relay, u[n].ctl.drive().safety.valve_relay);
      TEST_ASSERT_EQUAL(u[0].ctl.drive().safety.uv_power, u[n].ctl.drive().safety.uv_power);
      TEST_ASSERT_EQUAL(u[0].ctl.drive().spares, u[n].ctl.drive().spares);
      TEST_ASSERT_EQUAL(u[0].ctl.interlock().latchMask(), u[n].ctl.interlock().latchMask());
      TEST_ASSERT_TRUE(a.valve.state == c.valve.state && a.valve.mode == c.valve.mode &&
                       a.valve.closed_reason == c.valve.closed_reason);
      TEST_ASSERT_TRUE(a.uv.state == c.uv.state && a.uv.mode == c.uv.mode);
    }
  }
  // The run was worth comparing: it opened, latched, and the bad unit raised its alerts.
  TEST_ASSERT_TRUE(opened);
  TEST_ASSERT_TRUE(latched);
  TEST_ASSERT_TRUE(u[0].reg.listedCount() < u[2].reg.listedCount());
  TEST_ASSERT_GREATER_THAN(3, u[2].reg.notifySeq());
}

// FW-33: the Waveshare runs while any of its three features measures, and stops with the last.
void test_front_end_runs_for_each_feature() {
  for (Feature f : {Feature::Pump, Feature::Temperature}) {
    Unit u;
    u.ctl.setFeature(f, FeatureMode::On, u.now());
    u.bus = false;
    u.run_s(10);
    TEST_ASSERT_TRUE(u.rec(AlertId::ModbusComm)->active);
    const pressure::View none{};  // `pressure` is off, and stays unmeasured
    const auto           s = u.snap();
    TEST_ASSERT_EQUAL_MEMORY(&none, &s.pressure, sizeof none);
    u.set(FeatureMode::On);
    u.set(FeatureMode::Off);  // one user stops, the other keeps it running
    u.run_s(3);
    TEST_ASSERT_TRUE(u.rec(AlertId::ModbusComm)->active);
    u.ctl.setFeature(f, FeatureMode::Off, u.now());
    u.run_s(3);
    TEST_ASSERT_EQUAL(0, u.reg.listedCount());
  }
  for (Feature f : {Feature::Mains, Feature::Droplet}) {
    Unit u;
    u.ctl.setFeature(f, FeatureMode::On, u.now());
    u.bus = false;
    u.run_s(10);
    TEST_ASSERT_EQUAL(0, u.reg.listedCount());
  }
}

// `transducer_rail` belongs to pressure and temperature. If `pump` keeps the front end running
// while both are off, a rail that's still bad is raised again when one comes back.
void test_rail_alert_returns_with_its_feature() {
  Unit u(FeatureMode::On);
  u.ctl.setFeature(Feature::Pump, FeatureMode::On, u.now());
  u.rail = 3000;
  u.run_s(20);
  TEST_ASSERT_TRUE(u.rec(AlertId::TransducerRail)->active);
  u.set(FeatureMode::Off);
  u.run_s(20);
  TEST_ASSERT_NULL(u.rec(AlertId::TransducerRail));
  u.ctl.setFeature(Feature::Temperature, FeatureMode::On, u.now());
  u.run_s(3);
  TEST_ASSERT_TRUE(u.rec(AlertId::TransducerRail)->active);
}

// Until their tasks ship, a slot reads unknown at every setting.
void test_slots_measure_nothing() {
  Unit u;
  for (size_t f = 0; f < config::kFeatureCount; ++f) {
    u.ctl.setFeature(static_cast<Feature>(f), FeatureMode::On, u.now());
  }
  u.plant.pump = true;
  u.run_s(60);
  auto s = u.snap();
  // `pump` reads the CT, and with no thresholds set it can't say (FW-14).
  TEST_ASSERT_EQUAL(-1, s.pump_on);
  TEST_ASSERT_TRUE(s.pump.source == pump::Source::Ct);
  TEST_ASSERT_EQUAL(-1, s.droplet.fresh);
  TEST_ASSERT_EQUAL(1, s.power.mains);  // built (FW-15)
  TEST_ASSERT_EQUAL(0, s.power.mains_loss_shutdown);
  TEST_ASSERT_EQUAL(-1, s.leaks.unmetered_draw);
  TEST_ASSERT_TRUE(s.temperature.p[0].f != s.temperature.p[0].f);
  TEST_ASSERT_TRUE(u.ctl.flush(u.now()));
  TEST_ASSERT_TRUE(u.ctl.benchDataReset(u.now()));
}

// FR-P7, contract §4.4: the old offsets go, and the next quiet period starts the median again.
void test_filter_replaced_seeds_the_offset_again() {
  Unit u(FeatureMode::On);
  u.run_s(400);
  TEST_ASSERT_TRUE(u.snap().pressure.have_offset);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 2, u.snap().pressure.dp_offset);
  u.p2 = 49;
  TEST_ASSERT_TRUE(u.ctl.filterReplaced(u.now()).result == interlock::Result::Accepted);
  TEST_ASSERT_FALSE(u.snap().pressure.have_offset);
  TEST_ASSERT_EQUAL(0, u.snap().pressure.offsets);
  u.run_s(400);
  TEST_ASSERT_EQUAL(1, u.snap().pressure.offsets);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 1, u.snap().pressure.dp_offset);
  // Also while it isn't measured.
  u.set(FeatureMode::Off);
  TEST_ASSERT_TRUE(u.ctl.filterReplaced(u.now()).result == interlock::Result::Accepted);
  u.set(FeatureMode::On);
  u.run_s(2);
  TEST_ASSERT_FALSE(u.snap().pressure.have_offset);
}

// FW-14: AI4 decides `pump_on` once `pump` is `on` and commissioned, DI 4 until then, and a dead CT is
// unknown, which stops the tripped-state detection. The three resets work.
void test_pump_on_follows_the_ct() {
  Unit u(FeatureMode::On);
  const config::Change c[] = {{config::Key::PumpOnA, 3.0}, {config::Key::PumpOffA, 2.0}};
  TEST_ASSERT_TRUE(u.ctl.configCommand(c, 2).result == interlock::Result::Accepted);
  u.plant.pump = true;
  u.ctl.setFeature(Feature::Pump, FeatureMode::Observe, u.now());
  u.run_s(5);
  TEST_ASSERT_EQUAL(1, u.snap().pump_on);
  TEST_ASSERT_EQUAL(0, u.snap().pump.running);
  u.ctl.setFeature(Feature::Pump, FeatureMode::On, u.now());
  TEST_ASSERT_EQUAL(0, u.snap().pump_on);
  u.amps = 8;
  u.run_s(5);
  TEST_ASSERT_EQUAL(1, u.snap().pump_on);
  TEST_ASSERT_TRUE(u.snap().pressure.draw);
  // The pump runs on and AI4 goes dead.
  u.amps = 0;
  for (int i = 0; i < 40; ++i) {
    u.p1 += 0.6;
    u.run_s(2);
  }
  TEST_ASSERT_EQUAL(-1, u.snap().pump_on);
  TEST_ASSERT_TRUE(u.rec(AlertId::CtFault)->active);
  u.p1 = u.p2 = 5;
  u.run_s(200);
  TEST_ASSERT_TRUE(u.snap().pressure.low == Low::Alarm);  // never `tripped`
  u.ctl.setFeature(Feature::Pump, FeatureMode::Off, u.now());
  TEST_ASSERT_EQUAL(1, u.snap().pump_on);
  TEST_ASSERT_NULL(u.rec(AlertId::CtFault));

  using controller::Baseline;
  for (Baseline b : {Baseline::PumpStart, Baseline::PumpCurrent, Baseline::DpOffset}) {
    TEST_ASSERT_TRUE(u.ctl.resetBaseline(b, u.now()).result == interlock::Result::Accepted);
  }
  Unit o(FeatureMode::Observe);
  o.run_s(200);
  TEST_ASSERT_TRUE(o.snap().pressure.have_offset);
  o.ctl.resetBaseline(Baseline::DpOffset, o.now());
  TEST_ASSERT_FALSE(o.snap().pressure.have_offset);
}

// One unit has every feature off and the other has every feature at `on`, but `mains` at `observe`: at
// `on` it acts, by design (FR-PW4, test_power). Through an opening,
// a long mains outage, a UV fault, a clear and a panel shutdown, the relays, the states, the latches
// and the warm-reset record agree at every pass, pump starts that never settle included: no module has a way to the interlock.
void test_no_slot_moves_a_relay() {
  Unit u[2];
  for (size_t f = 0; f < config::kFeatureCount; ++f) {
    u[1].ctl.setFeature(static_cast<Feature>(f), FeatureMode::On, u[1].now());
  }
  u[1].ctl.setFeature(Feature::Mains, FeatureMode::Observe, u[1].now());
  const config::Change set[] = {{config::Key::PumpOnA, 3.0}, {config::Key::PumpOffA, 2.0}};
  for (Unit& x : u) x.ctl.configCommand(set, 2);
  bool opened = false, latched = false, open_without_mains = false;
  for (uint32_t i = 0; i < 25 * 1800; ++i) {
    const uint32_t s = i / 25;
    for (Unit& x : u) {
      if (i == 25 * 2) x.ctl.uvCommand(interlock::UvCmd::On, x.now());
      if (i == 25 * 3) x.ctl.valveCommand(interlock::ValveCmd::OpenRequest, x.now());
      x.plant.pump    = s % 150 < 60;
      x.amps          = s % 150 >= 60 ? 0 : s % 300 < 150 && s % 150 < 5 ? 21 : 8;
      x.plant.mains   = s < 300 || s > 700;
      x.plant.lamp_ok = s < 900 || s > 950;
      if (i == 25 * 1000) x.ctl.panelClear(x.now());
      if (i == 25 * 1001) x.ctl.valveCommand(interlock::ValveCmd::OpenRequest, x.now());
      if (i == 25 * 1600) x.ctl.panelShutdown(x.now());
      x.step();
    }
    const auto a = u[0].snap();
    const auto c = u[1].snap();
    opened       = opened || a.valve.state == interlock::ValveState::Open;
    latched      = latched || u[0].ctl.interlock().anyLatch();
    open_without_mains =
        open_without_mains || (s > 690 && s < 700 && a.valve.state == interlock::ValveState::Open);
    TEST_ASSERT_EQUAL(u[0].ctl.drive().safety.valve_relay, u[1].ctl.drive().safety.valve_relay);
    TEST_ASSERT_EQUAL(u[0].ctl.drive().safety.uv_power, u[1].ctl.drive().safety.uv_power);
    TEST_ASSERT_EQUAL(u[0].ctl.interlock().latchMask(), u[1].ctl.interlock().latchMask());
    TEST_ASSERT_TRUE(a.valve.state == c.valve.state && a.valve.mode == c.valve.mode &&
                     a.valve.closed_reason == c.valve.closed_reason);
    TEST_ASSERT_TRUE(a.uv.state == c.uv.state && a.uv.mode == c.uv.mode);
    const warm::Record wa = u[0].ctl.warmRecord(u[0].now()), wc = u[1].ctl.warmRecord(u[1].now());
    TEST_ASSERT_EQUAL(wa.latches, wc.latches);
    TEST_ASSERT_EQUAL(wa.spares, wc.spares);
    TEST_ASSERT_EQUAL(wa.force_off, wc.force_off);
    TEST_ASSERT_TRUE(wa.uv_reset == wc.uv_reset && wa.valve_reset == wc.valve_reset);
  }
  TEST_ASSERT_TRUE(opened);
  TEST_ASSERT_TRUE(latched);
  TEST_ASSERT_TRUE(open_without_mains);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_off_does_nothing);
  RUN_TEST(test_observe_measures_from_the_first_tick);
  RUN_TEST(test_missing_waveshare_by_setting);
  RUN_TEST(test_tripped_follows_di4);
  RUN_TEST(test_history_is_saved_and_reset);
  RUN_TEST(test_no_pressure_input_moves_a_relay);
  RUN_TEST(test_front_end_runs_for_each_feature);
  RUN_TEST(test_rail_alert_returns_with_its_feature);
  RUN_TEST(test_slots_measure_nothing);
  RUN_TEST(test_filter_replaced_seeds_the_offset_again);
  RUN_TEST(test_pump_on_follows_the_ct);
  RUN_TEST(test_no_slot_moves_a_relay);
  return UNITY_END();
}

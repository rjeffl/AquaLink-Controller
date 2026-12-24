// SPDX-License-Identifier: MIT
//
// FW-27: the water-system control, the panel lock and the interlock test (FR-A10, FR-UV9;
// contract §3.13, §4.2b, §4.6a). SAFETY-CRITICAL.
//
// The whole model as on the device: io at 25 Hz with the debouncer and HoldGuard, logic at 2 Hz,
// the simulated plant fed from the relays themselves, and resets that keep NVS, the RTC memory and
// the relay latches. Every step checks the one limit that matters most: Relay 1 is never on past
// UV for more than 10 s.

#include <unity.h>

#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/interlock.h"
#include "logic/sim_plant.h"
#include "logic/warm_reset.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using namespace aqualink::interlock;
using alerts::AlertId;
using config::ControlMode;
using config::Key;
using config::UvReset;
using config::ValveReset;
using controller::BootReason;
using controller::Controller;
using controller::DiFrame;
using warm::Kind;

namespace {

constexpr int64_t     kT0       = 1800000000;
constexpr ControlMode kModes[]  = {ControlMode::Manual, ControlMode::Auto};
constexpr Kind        kResets[] = {Kind::Cold, Kind::Planned, Kind::Crash};
constexpr AlertId     kLatches[] = {AlertId::UvFault, AlertId::UvSenseFault,
                                    AlertId::ValveCircuitFault, AlertId::ValveBranchFault,
                                    AlertId::InterlockFault};

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  bool     fail_writes = false;
  const char* fail_key = nullptr;  // only this record's writes fail
  uint32_t tried       = 0;  // writes of "modes", failed ones too
  uint32_t tried_latch = 0;  // the same for "latch"
  const char* read_error = nullptr;  // this record can't be read, whether it's there or not
  bool        dead       = false;    // NVS didn't open
  std::function<void()> on_write;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    if (dead || (read_error != nullptr && std::strcmp(key, read_error) == 0)) {
      *len = kReadError;
      return false;
    }
    auto it = data.find(key);
    *len    = it == data.end() ? 0 : it->second.size();
    if (*len == 0 || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t len) override {
    tried += std::strcmp(key, Controller::kModesKey) == 0;
    tried_latch += std::strcmp(key, storage::LatchStore::kKey) == 0;
    if (on_write) on_write();
    if (dead || fail_writes || (fail_key != nullptr && std::strcmp(key, fail_key) == 0)) return false;
    data[key].assign(d, d + len);
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

struct Firmware {
  config::Config        cfg;
  alerts::AlertRegistry reg;
  Controller            ctl;
  debounce::Debouncer   di;
  HoldGuard             guard;
  explicit Firmware(FakeNvs& n) : ctl(cfg, n, reg) {}
};

struct Device {
  FakeNvs     nvs;
  sim::Plant  plant;
  uint8_t     mem[warm::kMemLen] = {};
  bool        ac = false, k1 = false;  // the relays
  ControlMode mode;
  ValveReset  valve_set = ValveReset::Reopen;
  UvReset     uv_set    = UvReset::Hold;
  uint32_t    limit_s   = 10;
  uint32_t    settle_s  = 5;
  std::unique_ptr<Firmware> fw;
  uint64_t    ms = 0, wall_ms = 0;  // this boot's clock, the house's
  bool        mains_lost = false;
  bool        bus_dead   = false;  // no input reads
  bool        stalled    = false;  // the logic task doesn't run
  bool        use_guard  = true;
  uint32_t    alone_ms   = 0;  // Relay 1 on with UV off, so far
  uint32_t    longest_ms = 0;  // ... at most since clear_longest()

  explicit Device(ControlMode m) : mode(m) {
    plant.warm_s = 20;
    boot(Kind::Cold);
  }
  Controller& ctl() { return fw->ctl; }
  clock::Now  now() const {
    return clock::Now{static_cast<uint32_t>(ms / 1000), kT0 + static_cast<int64_t>(wall_ms / 1000),
                      static_cast<uint32_t>(ms)};
  }
  // `keep_mem`: a brownout or a chip reset, which may leave the RTC memory readable.
  void boot(Kind kind, bool keep_mem = false) {
    if (kind == Kind::Cold) {
      ac = k1 = false;
      if (!keep_mem) std::memset(mem, 0xA5, sizeof mem);
    }
    warm::Record     r;
    const bool       have = warm::load(mem, &r);
    const warm::Boot b    = warm::decide(have ? &r : nullptr, kind, warm::Latches{true, ac, k1, 0});
    ac = ac && b.start.hold_uv;
    k1 = k1 && b.start.hold_valve;
    warm::save(mem, b.record);
    ms = 0;
    fw = std::make_unique<Firmware>(nvs);
    fw->cfg.setControlMode(mode);
    fw->cfg.setValveReset(valve_set);
    fw->cfg.setUvReset(uv_set);
    fw->cfg.setFeature(config::Feature::Mains, config::FeatureMode::On);
    fw->cfg.set(Key::InterlockTestS, limit_s);
    fw->cfg.set(Key::UvSenseSettleS, settle_s);
    fw->cfg.set(Key::UvMinOnS, 90);
    fw->cfg.set(Key::UvMinOffS, 60);
    fw->ctl.begin(kind == Kind::Cold      ? BootReason::PowerOn
                  : kind == Kind::Planned ? BootReason::Software
                                          : BootReason::Panic,
                  storage::LoadReport{}, now(), b);
    drive();
  }
  void drive() {
    Outputs o = fw->ctl.outputs();
    if (use_guard) o = fw->guard.limit(o, static_cast<uint32_t>(ms));
    ac = o.uv_power;
    k1 = o.valve_relay;
  }
  void step() {
    ms += 40;
    wall_ms += 40;
    alone_ms = k1 && !ac ? alone_ms + 40 : 0;
    if (alone_ms > longest_ms) longest_ms = alone_ms;
    TEST_ASSERT_LESS_OR_EQUAL_UINT32_MESSAGE(kTestMaxMs, alone_ms, "Relay 1 on past UV");
    const uint8_t raw = plant.inputs(Outputs{ac, k1}, static_cast<uint32_t>(wall_ms / 1000));
    if (bus_dead) {
      fw->di.readFailed();
    } else {
      fw->di.sample(raw);
    }
    if (ms % 500 < 40 && !stalled) tick();
    drive();
  }
  void tick() {
    fw->ctl.requestMainsLoss(mains_lost);
    fw->ctl.tick(DiFrame{fw->di.levels(), fw->di.valid()}, now());
    if (fw->ctl.warmRecordDue()) warm::save(mem, fw->ctl.warmRecord(now()));
  }
  void run_ms(uint32_t t) {
    for (uint32_t i = 0; i < t / 40; ++i) step();
  }
  void run_s(uint32_t s) { run_ms(s * 1000); }
  void until(const std::function<bool()>& f, uint32_t max_s, const char* what) {
    for (uint32_t i = 0; i < max_s * 25; ++i) {
      if (f()) return;
      step();
    }
    TEST_FAIL_MESSAGE(what);
  }
  controller::Snapshot snap() const { return fw->ctl.snapshot(now()); }
  SystemView sys() const { return snap().system; }
  Phase      phase() const { return sys().phase; }
  TestResult result() const { return sys().test.result; }
  bool       latched(AlertId id) const { return fw->ctl.interlock().latched(id); }
  void       until_phase(Phase p, uint32_t max_s = 400) {
    until([&] { return phase() == p; }, max_s, wire(p));
  }
  // The system on, from any source, and settled long enough for an off to act at once.
  void open() {
    run_s(1);
    ctl().systemCommand(SystemCmd::On, now());
    until_phase(Phase::On);
    run_s(100);
    TEST_ASSERT_TRUE(ac && k1);
    longest_ms = 0;
  }
  CmdResult off(Source src = Source::Remote) { return ctl().systemCommand(SystemCmd::Off, now(), src); }
  void expect_off() {
    TEST_ASSERT_FALSE(ac);
    TEST_ASSERT_FALSE(k1);
  }
};

void expect(Result want, const char* reason, const CmdResult& r) {
  TEST_ASSERT_EQUAL_STRING(wire(want), wire(r.result));
  TEST_ASSERT_EQUAL_STRING(reason, r.reason);
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- FR-UV9: pass, fail, inconclusive -------------------------------------------------------

void test_pass() {
  for (ControlMode m : kModes) {
    for (bool uv_only : {false, true}) {  // `cmd/uv off` runs it too
      Device d(m);
      d.open();
      const CmdResult r = uv_only ? d.ctl().uvCommand(UvCmd::Off, d.now()) : d.off();
      expect(Result::Accepted, "", r);
      d.step();
      TEST_ASSERT_FALSE(d.ac);
      TEST_ASSERT_TRUE(d.k1);
      TEST_ASSERT_TRUE(d.phase() == Phase::Testing);
      TEST_ASSERT_INT32_WITHIN(1, 10, d.sys().phase_s);
      TEST_ASSERT_TRUE(d.snap().valve.pending_close);
      d.until_phase(Phase::Off, 5);
      d.step();
      d.expect_off();
      TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
      TEST_ASSERT_LESS_OR_EQUAL_UINT32(1000, d.longest_ms);
      TEST_ASSERT_LESS_OR_EQUAL_UINT32(1000, d.sys().test.drop_ms);
      TEST_ASSERT_GREATER_THAN_UINT32(0, d.sys().test.drop_ms);
      TEST_ASSERT_TRUE(d.sys().planned);
      TEST_ASSERT_FALSE(d.sys().on);
      TEST_ASSERT_EQUAL_STRING("command", wire(d.snap().valve.closed_reason));
      TEST_ASSERT_EQUAL_STRING("command", wire(d.snap().uv.off_reason));
      d.run_s(60);
      TEST_ASSERT_FALSE(d.snap().any_latch);
      // Saved.
      const TestRecord was = d.sys().test;
      d.boot(Kind::Cold);
      TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
      TEST_ASSERT_EQUAL_INT64(was.unix_s, d.sys().test.unix_s);
      TEST_ASSERT_EQUAL_UINT32(was.drop_ms, d.sys().test.drop_ms);
    }
  }
}

// A contact that opens late still passes, right up to the limit.
void test_slow_contact() {
  Device d(ControlMode::Manual);
  d.open();
  d.plant.contact_stuck = true;
  d.off();
  d.run_ms(7000);
  d.plant.contact_stuck = false;
  d.run_ms(1000);
  TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
  TEST_ASSERT_UINT32_WITHIN(700, 7300, d.sys().test.drop_ms);
  TEST_ASSERT_FALSE(d.snap().any_latch);
}

void test_fail_latches_within_the_limit() {
  for (ControlMode m : kModes) {
    for (uint32_t limit = 2; limit <= 10; ++limit) {
      Device d(m);
      d.limit_s = limit;
      d.boot(Kind::Cold);
      d.open();
      d.plant.contact_stuck = true;
      d.off();
      d.run_s(12);
      d.expect_off();
      TEST_ASSERT_LESS_OR_EQUAL_UINT32(limit * 1000, d.longest_ms);
      TEST_ASSERT_GREATER_OR_EQUAL_UINT32(limit * 1000 - 600, d.longest_ms);
      TEST_ASSERT_TRUE(d.result() == TestResult::Failed);
      TEST_ASSERT_TRUE(d.latched(AlertId::InterlockFault));
      TEST_ASSERT_TRUE(d.phase() == Phase::Fault);
      TEST_ASSERT_FALSE(d.fw->guard.tripped());  // logic did it by itself
      // Only the panel clears it, and a power cut doesn't.
      d.plant.contact_stuck = false;
      for (Kind k : kResets) {
        d.boot(k);
        d.run_s(70);
        TEST_ASSERT_TRUE(d.latched(AlertId::InterlockFault));
        expect(Result::Rejected, "interlock: interlock_fault",
               d.ctl().systemCommand(SystemCmd::On, d.now()));
        TEST_ASSERT_TRUE(d.ctl().ack(AlertId::InterlockFault, alerts::AckSource::Remote, d.now()) ==
                         alerts::AckResult::RequiresPanel);
      }
      d.ctl().panelClear(d.now());
      TEST_ASSERT_FALSE(d.snap().any_latch);
      expect(Result::Deferred, "uv_warming", d.ctl().systemCommand(SystemCmd::On, d.now()));
      d.until_phase(Phase::On);
    }
  }
}

// DI 2 stuck at ready. 12 V may go or stay.
void test_di2_stuck_at_ready() {
  for (bool stuck : {false, true}) {
    Device d(ControlMode::Auto);
    d.open();
    d.plant.nc_open       = true;
    d.plant.contact_stuck = stuck;
    d.off();
    d.run_s(12);
    d.expect_off();
    TEST_ASSERT_TRUE(d.latched(AlertId::UvSenseFault));  // FR-UV8, at its 5 s
    TEST_ASSERT_FALSE(d.latched(AlertId::InterlockFault));
    TEST_ASSERT_FALSE(d.latched(AlertId::ValveCircuitFault));
    TEST_ASSERT_TRUE(d.result() == TestResult::Inconclusive);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(6000, d.longest_ms);

    // With a settle time past the limit, the limit decides.
    Device e(ControlMode::Auto);
    e.settle_s = 30;
    e.boot(Kind::Cold);
    e.open();
    e.run_s(30);
    e.plant.nc_open       = true;
    e.plant.contact_stuck = stuck;
    e.off();
    e.run_s(12);
    e.expect_off();
    TEST_ASSERT_TRUE(e.result() == (stuck ? TestResult::Failed : TestResult::Inconclusive));
    TEST_ASSERT_EQUAL(stuck, e.latched(AlertId::InterlockFault));
    e.run_s(30);
    TEST_ASSERT_TRUE(e.latched(AlertId::UvSenseFault));
  }
}

// --- each protective cause, at every logic tick of a test that would otherwise fail ----------

void test_protective_causes_end_the_test() {
  enum Cause { kBranch, kMains, kPanel, kInputs, kCauses };
  for (ControlMode m : kModes) {
    Device ready(m);
    ready.open();
    for (int c = 0; c < kCauses; ++c) {
      for (uint32_t at = 0; at < 9000; at += 480) {
        Device d(m);
        d.open();
        d.plant.contact_stuck = true;
        d.off();
        d.run_ms(at + 40);
        TEST_ASSERT_TRUE(d.k1);
        const uint32_t before = d.alone_ms;
        switch (c) {
          case kBranch: d.plant.fuse_ok = false;       break;
          case kMains:  d.mains_lost = true;           break;
          case kPanel:  d.ctl().panelShutdown(d.now()); break;
          case kInputs: d.bus_dead = true;             break;
        }
        // The panel at once; the rest at the first tick past the debounce (a lost bus: 1 s).
        const uint32_t max = c == kPanel ? 80 : c == kInputs ? 1600 : c == kBranch ? 720 : 560;
        d.run_ms(max);
        d.expect_off();
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(before + max, d.longest_ms);
        // Near the limit the test may have failed first, which is as good.
        if (at < 7000) {
          TEST_ASSERT_TRUE(d.result() == TestResult::Inconclusive);
          TEST_ASSERT_FALSE(d.latched(AlertId::InterlockFault));
        }
        d.run_s(5);
        d.expect_off();
      }
    }
  }
}

// --- when it doesn't run ----------------------------------------------------------------------

void test_no_test_without_cause() {
  // A valve-only close.
  Device a(ControlMode::Manual);
  a.open();
  a.ctl().valveCommand(ValveCmd::Closed, a.now());
  a.run_s(2);
  TEST_ASSERT_TRUE(a.ac && !a.k1);
  TEST_ASSERT_TRUE(a.result() == TestResult::None);
  // Then UV off with the valve closed.
  a.off();
  a.run_s(2);
  a.expect_off();
  TEST_ASSERT_TRUE(a.result() == TestResult::None);
  // A lamp fault, a mains loss, an immediate panel off.
  for (int c = 0; c < 3; ++c) {
    for (ControlMode m : kModes) {
      Device d(m);
      d.open();
      d.plant.contact_stuck = true;
      if (c == 0) d.plant.lamp_ok = false;
      if (c == 1) d.mains_lost = true;
      if (c == 2) d.ctl().panelShutdown(d.now());
      d.run_s(3);
      TEST_ASSERT_FALSE(d.k1);
      TEST_ASSERT_TRUE(d.result() == TestResult::None);
      TEST_ASSERT_LESS_OR_EQUAL_UINT32(40, d.longest_ms);
    }
  }
  // A valve with no 12 V: nothing to see.
  Device e(ControlMode::Manual);
  e.open();
  e.plant.valve_wire_ok = false;
  e.run_s(1);
  e.off();
  e.run_ms(80);
  e.expect_off();
  TEST_ASSERT_TRUE(e.result() == TestResult::None);
}

// A restart asked for in a test waits for its end, and never past the limit.
void test_restart_waits_for_the_test() {
  Device d(ControlMode::Auto);
  d.open();
  d.plant.contact_stuck = true;
  d.off();
  d.run_s(1);
  TEST_ASSERT_GREATER_THAN_UINT32(0, d.ctl().requestRestart(d.now()));
  TEST_ASSERT_FALSE(d.ctl().restartDue(d.now()));
  d.run_s(10);
  TEST_ASSERT_TRUE(d.ctl().restartDue(d.now()));
  TEST_ASSERT_TRUE(d.result() == TestResult::Failed);
  d.ctl().flush(d.now());
  d.boot(Kind::Planned);
  TEST_ASSERT_TRUE(d.result() == TestResult::Failed);  // not overwritten by the reset
}

// --- a logic task that's late or gone ---------------------------------------------------------

void test_stalled_logic() {
  for (uint32_t stall : {600u, 3000u, 8000u, 9400u, 12000u, 60000u}) {
    Device d(ControlMode::Manual);
    d.open();
    d.plant.contact_stuck = true;
    d.off();
    d.run_ms(520);
    d.stalled = true;
    d.run_ms(stall);  // step() checks the 10 s
    d.stalled = false;
    d.run_s(2 + (stall < 10000 ? (10000 - stall) / 1000 : 0));
    d.expect_off();
    TEST_ASSERT_TRUE(d.result() == TestResult::Failed || d.result() == TestResult::Inconclusive);
  }
  // HoldGuard's own cut takes the 12 V away. That isn't a pass.
  Device d(ControlMode::Manual);
  d.open();
  d.plant.contact_stuck = true;
  d.off();
  d.stalled = true;
  d.run_s(20);
  TEST_ASSERT_TRUE(d.fw->guard.tripped());
  d.stalled = false;
  d.run_s(1);
  TEST_ASSERT_TRUE(d.result() == TestResult::Inconclusive);
}

void test_hold_guard_alone() {
  HoldGuard      g;
  const Outputs  both{true, true}, valve{false, true}, none{false, false};
  uint32_t       t = UINT32_MAX - 3000;  // through the wrap
  for (int i = 0; i < 1000; ++i, t += 40) TEST_ASSERT_TRUE(g.limit(both, t).valve_relay);
  uint32_t on = 0;
  while (g.limit(valve, t).valve_relay) {
    t += 40;
    on += 40;
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(kTestMaxMs, on);
  }
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(9900, on);
  TEST_ASSERT_TRUE(g.tripped());
  for (int i = 0; i < 1000; ++i, t += 40) TEST_ASSERT_FALSE(g.limit(valve, t).valve_relay);
  g.limit(none, t);
  TEST_ASSERT_FALSE(g.tripped());
  TEST_ASSERT_TRUE(g.limit(valve, t).valve_relay);
}

// --- a reset in every phase -------------------------------------------------------------------

void test_reset_in_every_phase() {
  const Phase phases[] = {Phase::Off, Phase::OffWait, Phase::Testing, Phase::UvWait,
                          Phase::UvWarming, Phase::ValveWait, Phase::ValveClosed, Phase::On,
                          Phase::MainsLoss, Phase::Fault};
  for (ControlMode m : kModes) {
    for (ValveReset vr : {ValveReset::Close, ValveReset::Reopen, ValveReset::Hold}) {
      for (Kind k : kResets) {
        for (Phase p : phases) {
          Device d(m);
          d.valve_set = vr;
          d.boot(Kind::Cold);
          d.run_s(1);
          d.ctl().systemCommand(SystemCmd::On, d.now());
          switch (p) {
            case Phase::Off:
              d.ctl().systemCommand(SystemCmd::Off, d.now());
              break;
            case Phase::OffWait:
              d.until_phase(Phase::On);
              d.run_s(2);
              d.off();
              break;
            case Phase::Testing:
              d.until_phase(Phase::On);
              d.run_s(100);
              d.plant.contact_stuck = true;
              d.off();
              d.run_s(3);
              break;
            case Phase::ValveWait:
              d.until_phase(Phase::On);
              d.run_s(100);
              d.ctl().valveCommand(ValveCmd::Closed, d.now());
              d.run_s(2);
              d.ctl().systemCommand(SystemCmd::On, d.now());
              break;
            case Phase::ValveClosed:
              d.until_phase(Phase::On);
              d.run_s(100);
              d.ctl().valveCommand(ValveCmd::Closed, d.now());
              break;
            case Phase::MainsLoss:
              d.mains_lost = true;
              break;
            case Phase::Fault:
              d.plant.nc_open = true;
              break;
            default: break;
          }
          d.until_phase(p);
          d.run_ms(520);  // a tick, as the device has right after a command
          const bool was_on = d.sys().on;
          d.longest_ms      = 0;
          d.boot(k);
          TEST_ASSERT_FALSE_MESSAGE(d.k1 && !d.ac, wire(p));  // before anything runs
          TEST_ASSERT_FALSE_MESSAGE(d.sys().phase == Phase::Testing, wire(p));
          d.run_s(1);
          if (p == Phase::Testing) {
            d.expect_off();
            // A power cut takes the record with it: the last saved result stands.
            TEST_ASSERT_TRUE(d.result() == (k == Kind::Cold ? TestResult::None
                                                            : TestResult::Inconclusive));
          }
          TEST_ASSERT_TRUE(d.latched(AlertId::UvSenseFault) == (p == Phase::Fault));
          d.run_s(300);
          char msg[80];
          std::snprintf(msg, sizeof msg, "%s %s reset=%d valve_reset=%d was_on=%d", wire(p),
                        config::wire(m), static_cast<int>(k), static_cast<int>(vr), was_on);
          // Off stays off; and what a power cut ends in `manual` stays ended (contract §4.0).
          if (!was_on || p == Phase::OffWait || p == Phase::Testing) TEST_ASSERT_FALSE_MESSAGE(d.ac || d.k1, msg);
          if (m == ControlMode::Manual && k == Kind::Cold) TEST_ASSERT_FALSE_MESSAGE(d.ac || d.k1, msg);
          if (p == Phase::Fault || p == Phase::MainsLoss) TEST_ASSERT_FALSE(d.k1);
          TEST_ASSERT_FALSE(d.latched(AlertId::InterlockFault));
          if (m == ControlMode::Auto && was_on && p != Phase::Fault && p != Phase::MainsLoss) {
            TEST_ASSERT_TRUE_MESSAGE(d.ac, wire(p));
          }
        }
      }
    }
  }
}

// --- FR-A10: off is saved, and the panel lock --------------------------------------------------

std::vector<uint8_t> modes_record(uint8_t version, UvMode uv, ValveMode valve, int byte7) {
  std::vector<uint8_t> b = {'A', 'Q', 'M', 'D', version, static_cast<uint8_t>(uv),
                            static_cast<uint8_t>(valve)};
  if (byte7 >= 0) b.push_back(static_cast<uint8_t>(byte7));
  const uint32_t crc = storage::crc32(b.data(), b.size());
  for (int k = 0; k < 4; ++k) b.push_back(static_cast<uint8_t>(crc >> (8 * k)));
  return b;
}

// Every off, from HA or the panel, locked or not, stays off through everything but an `on`.
void test_off_and_lock_survive_everything() {
  for (ControlMode m : kModes) {
    for (int how = 0; how < 3; ++how) {  // HA's off, the panel's planned off, its immediate off
      for (bool lock : {false, true}) {
        for (Kind k : kResets) {
          Device d(m);
          d.open();
          if (how == 0) d.off();
          if (how == 1) d.off(Source::Panel);
          if (how == 2) d.ctl().panelShutdown(d.now());
          if (lock) {
            expect(Result::Accepted, "", d.ctl().panelLock(true));
            // A reset in the same instant: saved with the press, not a tick later.
            d.boot(k);
            TEST_ASSERT_TRUE(d.sys().locked);
          }
          d.run_s(5);
          for (int i = 0; i < 2; ++i) {
            d.boot(k);
            TEST_ASSERT_EQUAL(lock, d.sys().locked);
            TEST_ASSERT_FALSE(d.sys().on);
            d.run_s(200);
            d.expect_off();
          }
          d.mains_lost = true;  // and a mains loss and return
          d.run_s(5);
          d.mains_lost = false;
          d.run_s(200);
          d.expect_off();
          d.ctl().setControlMode(m == ControlMode::Manual ? ControlMode::Auto : ControlMode::Manual);
          d.run_s(200);
          d.expect_off();
          TEST_ASSERT_EQUAL(lock, d.sys().locked);
          if (lock) {
            expect(Result::Rejected, "panel_locked", d.ctl().systemCommand(SystemCmd::On, d.now()));
            expect(Result::Accepted, "", d.ctl().panelLock(false));
            d.run_s(200);
            d.expect_off();  // unlocking turns nothing on
          }
          // Whoever turned it off, HA may turn it on.
          TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now()).result != Result::Rejected);
          d.until_phase(Phase::On);
        }
      }
    }
  }
}

void test_remote_on_and_open_are_refused_while_locked() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.off(Source::Panel);
    d.run_s(5);
    TEST_ASSERT_EQUAL_STRING("panel_shutdown", wire(d.snap().uv.off_reason));
    TEST_ASSERT_EQUAL_STRING("command", wire(d.snap().valve.closed_reason));
    d.ctl().panelLock(true);
    auto refused = [&] {
      expect(Result::Rejected, "panel_locked", d.ctl().systemCommand(SystemCmd::On, d.now()));
      for (UvCmd c : {UvCmd::On, UvCmd::Auto})
        expect(Result::Rejected, "panel_locked", d.ctl().uvCommand(c, d.now()));
      for (ValveCmd c : {ValveCmd::OpenRequest, ValveCmd::Auto})
        expect(Result::Rejected, "panel_locked", d.ctl().valveCommand(c, d.now()));
    };
    refused();
    d.run_s(200);
    d.expect_off();
    // The panel itself works as normal, in one step.
    TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now(), Source::Panel).result !=
                     Result::Rejected);
    d.until_phase(Phase::On);
    TEST_ASSERT_TRUE(d.sys().locked);
    refused();  // on already, and still refused
    d.run_s(100);
    TEST_ASSERT_TRUE(d.ac && d.k1);
    // Off and close from HA always work.
    TEST_ASSERT_TRUE(d.ctl().valveCommand(ValveCmd::Closed, d.now()).result != Result::Rejected);
    d.run_s(40);
    TEST_ASSERT_TRUE(d.ac && !d.k1);
    refused();
    TEST_ASSERT_TRUE(d.ctl().valveCommand(ValveCmd::OpenRequest, d.now(), Source::Panel).result !=
                     Result::Rejected);
    d.until_phase(Phase::On);
    d.run_s(100);
    TEST_ASSERT_TRUE(d.off().result != Result::Rejected);
    d.run_s(20);
    d.expect_off();
    TEST_ASSERT_EQUAL_STRING("command", wire(d.snap().uv.off_reason));
    TEST_ASSERT_TRUE(d.sys().locked);
    d.ctl().uvCommand(UvCmd::On, d.now(), Source::Panel);
    d.run_s(200);
    TEST_ASSERT_TRUE(d.ac);
    TEST_ASSERT_TRUE(d.ctl().uvCommand(UvCmd::Off, d.now()).result != Result::Rejected);
    d.run_s(20);
    d.expect_off();
    expect(Result::Accepted, "", d.ctl().panelLock(false));
    expect(Result::Ignored, "", d.ctl().panelLock(false));
  }
}

// A panel off or close, then a reset before the next tick: flash has it, the reset's record doesn't.
void test_panel_off_just_before_a_reset_holds() {
  for (ControlMode m : kModes) {
    for (ValveReset v : {ValveReset::Close, ValveReset::Reopen, ValveReset::Hold}) {
      for (Kind k : kResets) {
        for (int how = 0; how < 4; ++how) {
          Device d(m);
          d.valve_set = v;
          d.boot(Kind::Cold);
          d.open();
          if (how == 0) d.ctl().systemCommand(SystemCmd::Off, d.now(), Source::Panel);
          if (how == 1) d.ctl().uvCommand(UvCmd::Off, d.now(), Source::Panel);
          if (how == 2) d.ctl().panelShutdown(d.now());
          if (how == 3) d.ctl().valveCommand(ValveCmd::Closed, d.now(), Source::Panel);
          d.boot(k);
          TEST_ASSERT_FALSE(d.sys().on && how != 3 && m == ControlMode::Auto);
          d.run_s(300);
          TEST_ASSERT_FALSE(d.k1);
          if (how != 3) d.expect_off();
        }
      }
    }
  }
}

// Two devices, the same but for the lock, do the same things at the same moments: on, off with
// its test, power-up, a mains loss and a warm reset.
void test_lock_moves_nothing_in_any_phase() {
  for (ControlMode m : kModes) {
    for (uint32_t at = 0; at < 420; at += 7) {
      Device a(m), b(m);
      bool   seen_test = false;
      for (uint32_t t = 0; t < 900; ++t) {
        for (Device* d : {&a, &b}) {
          if (t == 5) d->ctl().systemCommand(SystemCmd::On, d->now(), Source::Panel);
          if (t == 250) d->plant.contact_stuck = true;  // stretches the test
          if (t == 252) d->off(Source::Panel);
          if (t == 258) d->plant.contact_stuck = false;
          if (t == 300) d->ctl().systemCommand(SystemCmd::On, d->now(), Source::Panel);
          if (t == 500) d->boot(Kind::Planned);
          if (t == 600) d->mains_lost = true;
          if (t == 620) d->mains_lost = false;
          if (t == 700) d->boot(Kind::Cold);
        }
        if (t == at) b.ctl().panelLock(true);
        if (t == at + 150) b.ctl().panelLock(false);
        if (t == at + 300) b.ctl().panelLock(true);
        a.run_s(1);
        b.run_s(1);
        seen_test = seen_test || a.phase() == Phase::Testing;
        TEST_ASSERT_EQUAL(a.ac, b.ac);
        TEST_ASSERT_EQUAL(a.k1, b.k1);
        TEST_ASSERT_TRUE(a.phase() == b.phase());
      }
      TEST_ASSERT_TRUE(seen_test);
      TEST_ASSERT_TRUE(a.result() == b.result());
      TEST_ASSERT_TRUE(b.sys().locked);
    }
  }
}

// Jeff's decision 2: the lock stops commands, not the automatic control.
void test_auto_returns_by_itself_while_locked() {
  Device d(ControlMode::Auto);
  d.open();
  d.ctl().panelLock(true);
  d.boot(Kind::Cold);
  TEST_ASSERT_TRUE(d.sys().locked);
  d.until_phase(Phase::On);
  d.mains_lost = true;
  d.run_s(5);
  d.expect_off();
  d.mains_lost = false;
  d.until_phase(Phase::On);
  TEST_ASSERT_TRUE(d.sys().locked);
}

void test_latch_clears_only_at_the_panel_locked_or_not() {
  for (bool lock : {false, true}) {
    Device d(ControlMode::Auto);
    d.open();
    d.plant.lamp_ok = false;
    d.run_s(5);
    TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
    d.plant.lamp_ok = true;
    d.ctl().panelLock(lock);
    d.ctl().panelLock(!lock);
    d.ctl().panelLock(lock);
    d.ctl().systemCommand(SystemCmd::On, d.now());
    d.ctl().ack(AlertId::UvFault, alerts::AckSource::Remote, d.now());
    d.run_s(100);
    TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
    TEST_ASSERT_FALSE(d.k1);
    d.ctl().panelClear(d.now());
    TEST_ASSERT_FALSE(d.latched(AlertId::UvFault));
    TEST_ASSERT_EQUAL(lock, d.sys().locked);
  }
}

// Decision 3. None of these can turn UV on or open the valve.
void test_settings_and_spares_work_while_locked() {
  Device d(ControlMode::Manual);
  d.run_s(1);
  d.ctl().panelLock(true);
  config::SettingChange c;
  c.setting = config::Setting::ControlMode;
  c.value   = static_cast<uint8_t>(ControlMode::Auto);
  expect(Result::Accepted, "", d.ctl().settingCommand(c, d.now()));
  c.setting = config::Setting::Spare;
  c.spare   = config::Spare::Relay3;
  c.value   = 1;
  expect(Result::Accepted, "", d.ctl().settingCommand(c, d.now()));
  expect(Result::Accepted, "", d.ctl().spareCommand(config::Spare::Relay3, true));
  d.run_s(200);
  d.expect_off();
}

// Version 2 had the panel hold. What it kept off becomes off, and unlocked.
void test_modes_record_version_2() {
  for (int hold = 0; hold <= 2; ++hold) {
    Device d(ControlMode::Auto);
    d.nvs.data[Controller::kModesKey] = modes_record(2, UvMode::Auto, ValveMode::Auto, hold);
    d.boot(Kind::Cold);
    TEST_ASSERT_FALSE(d.sys().locked);
    TEST_ASSERT_EQUAL(hold != 2, d.sys().on);
    d.run_s(300);
    TEST_ASSERT_EQUAL(hold != 2, d.ac);
    TEST_ASSERT_EQUAL(hold == 0, d.k1);
    TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now()).result != Result::Rejected);
    d.until_phase(Phase::On);
  }
}

// Off and unlocked, unless the warm-reset record still knows better.
void test_unreadable_modes_record() {
  for (bool lock : {false, true}) {
    Device d(ControlMode::Auto);
    d.open();
    d.ctl().panelLock(lock);
    d.run_s(1);
    const auto bad = modes_record(3, UvMode::Auto, ValveMode::Auto, 4);  // no such flag
    d.nvs.data[Controller::kModesKey] = bad;
    d.boot(Kind::Planned);
    TEST_ASSERT_EQUAL(lock, d.sys().locked);
    d.nvs.data[Controller::kModesKey] = bad;
    d.boot(Kind::Cold);
    TEST_ASSERT_FALSE(d.sys().locked);
    TEST_ASSERT_FALSE(d.sys().on);
    d.run_s(200);
    d.expect_off();
  }
}

// Version 1 had neither the hold nor the lock.
void test_modes_record_version_1() {
  Device d(ControlMode::Auto);
  d.nvs.data[Controller::kModesKey] = modes_record(1, UvMode::Auto, ValveMode::Auto, -1);
  d.boot(Kind::Cold);
  TEST_ASSERT_FALSE(d.sys().locked);
  TEST_ASSERT_TRUE(d.sys().on);
  d.until_phase(Phase::On);
}

// --- FR-A10 with a flash that can't be written -------------------------------------------------

// An off, a close or the lock outlasts every warm reset through the reset's own record: before the
// next tick or after it, with UV held or not, and across a second reset before the first tick.
void test_off_close_and_lock_hold_without_flash() {
  for (ControlMode m : kModes) {
    for (UvReset ur : {UvReset::Hold, UvReset::Off}) {
      for (Kind k : {Kind::Planned, Kind::Crash}) {
        for (int how = 0; how < 4; ++how) {
          for (uint32_t wait_s : {1u, 30u}) {
            for (int resets = 1; resets <= 2; ++resets) {
              Device d(m);
              d.uv_set = ur;
              d.boot(Kind::Cold);
              d.open();
              d.nvs.fail_writes = true;
              if (how == 0) d.off(Source::Panel);
              if (how == 1) d.ctl().panelShutdown(d.now());
              if (how == 2) d.ctl().valveCommand(ValveCmd::Closed, d.now(), Source::Panel);
              if (how == 3) d.off();  // HA's
              d.ctl().panelLock(true);
              d.run_s(wait_s);
              for (int i = 0; i < resets; ++i) d.boot(k);
              char msg[96];
              std::snprintf(msg, sizeof msg, "%s uv_reset=%d kind=%d how=%d wait=%u resets=%d",
                            config::wire(m), static_cast<int>(ur), static_cast<int>(k), how,
                            static_cast<unsigned>(wait_s), resets);
              TEST_ASSERT_TRUE_MESSAGE(d.sys().locked, msg);
              d.run_s(200);
              TEST_ASSERT_FALSE_MESSAGE(d.k1, msg);
              if (how != 2) TEST_ASSERT_FALSE_MESSAGE(d.ac, msg);
              // And once more, now from this boot's own state.
              d.boot(k);
              d.run_s(200);
              TEST_ASSERT_TRUE_MESSAGE(d.sys().locked, msg);
              TEST_ASSERT_FALSE_MESSAGE(d.k1, msg);
              if (how != 2) TEST_ASSERT_FALSE_MESSAGE(d.ac, msg);
            }
          }
        }
      }
    }
  }
}

// A power cut takes the reset's record too, so only flash is left. A brownout may keep the record.
void test_unsaved_off_through_a_power_cut() {
  for (bool keep : {false, true}) {
    Device d(ControlMode::Auto);
    d.open();
    d.nvs.fail_writes = true;
    d.off(Source::Panel);
    d.ctl().panelLock(true);
    d.run_s(20);
    TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::SaveFailed));  // it had warned
    d.boot(Kind::Cold, keep);
    TEST_ASSERT_EQUAL(keep, d.sys().locked);
    TEST_ASSERT_EQUAL(!keep, d.sys().on);
    d.run_s(200);
    TEST_ASSERT_EQUAL(!keep, d.ac);
    TEST_ASSERT_EQUAL(!keep, d.k1);
  }
}

// A saved `on` still comes back in `auto`: after a power cut, and after a warm reset with no usable
// record, whose stand-in reads as off. Twice, so the stand-in itself is read too.
void test_saved_on_comes_back_without_a_record() {
  for (UvReset ur : {UvReset::Hold, UvReset::Off}) {
    for (Kind k : kResets) {
      for (bool lock : {false, true}) {
        Device d(ControlMode::Auto);
        d.uv_set = ur;
        d.boot(Kind::Cold);
        d.open();
        d.ctl().panelLock(lock);
        std::memset(d.mem, 0x5A, sizeof d.mem);
        d.boot(k);
        d.boot(k == Kind::Cold ? Kind::Planned : k);
        TEST_ASSERT_EQUAL(lock, d.sys().locked);
        d.until_phase(Phase::On);
      }
    }
  }
}

// Offs that nobody asked for. A mains loss in `auto` ends by itself, through a reset or not. An off
// that's only there because flash couldn't be read says nothing, until someone locks it or asks for
// it. A crash loop's lasts until a command, whatever flash says.
void test_which_offs_count() {
  {
    Device d(ControlMode::Auto);
    d.open();
    d.nvs.fail_writes = true;
    d.mains_lost      = true;
    d.run_s(5);
    d.expect_off();
    d.boot(Kind::Crash);
    d.boot(Kind::Planned);
    d.run_s(5);
    d.mains_lost = false;
    d.until_phase(Phase::On);
  }
  for (bool missing : {false, true}) {
    for (int act = 0; act < 3; ++act) {  // nothing, a lock, an off that was `ignored`
      Device d(ControlMode::Auto);
      d.open();
      const auto good   = d.nvs.data[Controller::kModesKey];
      d.nvs.fail_writes = true;
      if (missing) d.nvs.data.erase(Controller::kModesKey);
      if (!missing) d.nvs.data[Controller::kModesKey] = {1, 2, 3};
      d.boot(Kind::Cold);
      TEST_ASSERT_FALSE(d.sys().on);
      d.run_s(30);
      if (act == 1) d.ctl().panelLock(true);
      if (act == 2) expect(Result::Ignored, "", d.off());
      d.run_s(1);
      d.nvs.data[Controller::kModesKey] = good;  // it reads again
      d.boot(Kind::Planned);
      d.boot(Kind::Planned);
      TEST_ASSERT_EQUAL(act == 0, d.sys().on);
      TEST_ASSERT_EQUAL(act == 1, d.sys().locked);
      d.run_s(200);
      TEST_ASSERT_EQUAL(act == 0, d.ac);
    }
  }
  Device d(ControlMode::Auto);
  d.open();
  d.nvs.fail_writes = true;
  for (int i = 0; i < 3; ++i) d.boot(Kind::Crash);
  TEST_ASSERT_FALSE(d.sys().on);
  d.boot(Kind::Planned);  // before the first tick
  d.run_s(200);
  d.expect_off();
  d.boot(Kind::Planned);
  d.run_s(200);
  d.expect_off();
}

// The panel or HA turns it off after a reset that held UV, before any input has settled.
void test_off_before_the_inputs_settle() {
  for (ControlMode m : kModes) {
    for (Source src : {Source::Remote, Source::Panel}) {
      for (bool flash : {true, false}) {
        for (Kind first : kResets) {
          for (Kind k : kResets) {
            if (!flash && k == Kind::Cold) continue;  // nothing is left to say so
            for (uint32_t wait_s : {1u, 5u, 60u}) {
              Device d(m);
              d.open();
              d.bus_dead = true;
              d.boot(first);
              d.nvs.fail_writes = !flash;
              d.off(src);
              d.run_s(wait_s);
              d.bus_dead = false;
              d.boot(k);
              TEST_ASSERT_FALSE(d.sys().on);
              d.run_s(200);
              d.expect_off();
              if (flash) {
                d.boot(Kind::Cold);
                d.run_s(200);
                d.expect_off();
              }
            }
          }
        }
      }
    }
  }
}

// Tried again at growing intervals, at once for a new change, and never forgotten.
void test_failed_saves_alert_and_back_off() {
  Device d(ControlMode::Auto);
  d.run_s(1);
  TEST_ASSERT_FALSE(d.ctl().modesUnsaved());
  auto listed = [&] { return d.fw->reg.listed(AlertId::SaveFailed); };
  d.nvs.fail_writes = true;
  d.nvs.tried       = 0;
  d.ctl().panelLock(true);
  TEST_ASSERT_EQUAL_UINT32(1, d.nvs.tried);
  d.run_s(12);
  TEST_ASSERT_EQUAL_UINT32(2, d.nvs.tried);  // at 5 s
  TEST_ASSERT_FALSE(listed());
  d.run_s(6);
  TEST_ASSERT_EQUAL_UINT32(3, d.nvs.tried);  // at 15 s
  TEST_ASSERT_TRUE(listed());
  d.run_s(3600);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(20, d.nvs.tried);
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(14, d.nvs.tried);
  const uint32_t before = d.nvs.tried;
  d.ctl().panelLock(false);
  TEST_ASSERT_EQUAL_UINT32(before + 1, d.nvs.tried);
  d.ctl().panelLock(true);
  // The next try succeeds: within 5 min, with nobody doing anything.
  d.nvs.fail_writes = false;
  d.run_s(301);
  TEST_ASSERT_FALSE(d.ctl().modesUnsaved());
  d.ctl().ackAllInfo(alerts::AckSource::Panel, d.now());
  TEST_ASSERT_FALSE(listed());  // resolved, so seeing it removes it
  const uint32_t done = d.nvs.tried;
  d.run_s(600);
  TEST_ASSERT_EQUAL_UINT32(done, d.nvs.tried);
  d.boot(Kind::Cold);
  TEST_ASSERT_TRUE(d.sys().locked);

  // A write that fails at boot is owed too.
  Device e(ControlMode::Auto);
  e.nvs.data.clear();
  e.nvs.fail_writes = true;
  e.boot(Kind::Cold);
  e.run_s(20);
  TEST_ASSERT_TRUE(e.fw->reg.listed(AlertId::SaveFailed));
  e.nvs.fail_writes = false;
  e.run_s(301);
  TEST_ASSERT_EQUAL(1, e.nvs.data.count(Controller::kModesKey));
}

// --- FW-31: latches and flash that can't be written ---------------------------------------------

// The system on, then a UV fault that latches and passes.
void latch_uv(Device& d) {
  d.open();
  d.plant.lamp_ok = false;
  d.until([&] { return d.latched(AlertId::UvFault); }, 60, "no latch");
  d.plant.lamp_ok = true;
  d.tick();
}

// The latch's write fails. Every reset keeps it, whether the retry has come or not, except a power
// cut that comes before the retry and takes the reset's record too.
void test_unsaved_latch_through_resets() {
  for (ControlMode m : kModes) {
    for (Kind k : kResets) {
      for (bool keep : {false, true}) {
        for (bool retried : {false, true}) {
          Device d(m);
          d.open();
          d.nvs.fail_writes = true;
          latch_uv(d);
          d.run_s(60);
          TEST_ASSERT_TRUE(d.ctl().latchesUnsaved());
          if (retried) {
            d.nvs.fail_writes = false;
            d.run_s(301);
            TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
          }
          const bool lost = k == Kind::Cold && !keep && !retried;
          d.boot(k, keep);
          TEST_ASSERT_EQUAL(!lost, d.latched(AlertId::UvFault));
          TEST_ASSERT_EQUAL(!lost, d.fw->reg.listed(AlertId::UvFault));
          if (lost) continue;
          d.run_s(300);
          TEST_ASSERT_FALSE(d.k1);
          // Flash is written after the reset at the latest: a power cut finds it there.
          d.nvs.fail_writes = false;
          d.run_s(301);
          TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
          d.boot(Kind::Cold);
          TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
          d.run_s(300);
          TEST_ASSERT_FALSE(d.k1);
        }
      }
    }
  }
}

// The record alone carries the latch over any number of resets before the first tick.
void test_unsaved_latch_through_resets_in_a_row() {
  for (Kind a : kResets) {
    for (Kind b : kResets) {
      Device d(ControlMode::Auto);
      d.open();
      d.nvs.fail_writes = true;
      latch_uv(d);
      d.boot(a, true);
      d.boot(b, true);
      d.boot(a, true);
      TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
    }
  }
}

// A panel clear's write fails. Until the retry, any reset brings the latch back. After it, none does.
void test_unsaved_clear_through_resets() {
  for (ControlMode m : kModes) {
    for (Kind k : kResets) {
      for (bool keep : {false, true}) {
        for (bool retried : {false, true}) {
          Device d(m);
          latch_uv(d);
          TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
          d.run_s(60);
          d.nvs.fail_writes = true;
          d.ctl().panelClear(d.now());
          TEST_ASSERT_FALSE(d.latched(AlertId::UvFault));
          d.run_s(60);
          TEST_ASSERT_FALSE(d.latched(AlertId::UvFault));  // a retry sets nothing
          TEST_ASSERT_TRUE(d.ctl().latchesUnsaved());
          if (retried) {
            d.nvs.fail_writes = false;
            d.run_s(301);
            TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
          }
          d.boot(k, keep);
          TEST_ASSERT_EQUAL(!retried, d.latched(AlertId::UvFault));
          if (retried) continue;
          d.run_s(300);
          TEST_ASSERT_FALSE(d.k1);
          // The panel still clears it, for good this time.
          d.nvs.fail_writes = false;
          d.ctl().panelClear(d.now());
          d.boot(Kind::Cold);
          TEST_ASSERT_FALSE(d.latched(AlertId::UvFault));
        }
      }
    }
  }
}

void test_failed_latch_saves_alert_and_back_off() {
  auto reason = [](Device& d) -> std::string {
    alerts::AlertRecord r[alerts::kAlertCount];
    const size_t n = d.fw->reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == AlertId::SaveFailed && r[i].active) return std::string(r[i].reason).substr(0, 11);
    }
    return "";
  };
  Device d(ControlMode::Manual);
  d.open();
  d.nvs.tried_latch = 0;
  d.nvs.fail_writes = true;
  d.plant.lamp_ok   = false;
  d.until([&] { return d.latched(AlertId::UvFault); }, 60, "no latch");
  d.plant.lamp_ok = true;
  TEST_ASSERT_EQUAL_UINT32(1, d.nvs.tried_latch);  // at once, by the interlock
  d.run_s(12);
  TEST_ASSERT_EQUAL_UINT32(2, d.nvs.tried_latch);  // at 5 s
  TEST_ASSERT_EQUAL_STRING("", reason(d).c_str());
  d.run_s(6);
  TEST_ASSERT_EQUAL_UINT32(3, d.nvs.tried_latch);  // at 15 s
  TEST_ASSERT_EQUAL_STRING("Fault latch", reason(d).c_str());
  d.run_s(3600);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(20, d.nvs.tried_latch);
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(14, d.nvs.tried_latch);

  // The clear is tried at once. The alert says what a power cut would do now.
  const uint32_t before = d.nvs.tried_latch;
  d.ctl().panelClear(d.now());
  TEST_ASSERT_EQUAL_UINT32(before + 1, d.nvs.tried_latch);
  d.tick();
  TEST_ASSERT_EQUAL_UINT32(before + 1, d.nvs.tried_latch);
  TEST_ASSERT_EQUAL_STRING("Fault clear", reason(d).c_str());

  // The modes fail too. One record that recovers doesn't hide the other.
  d.ctl().panelLock(true);
  d.run_s(20);
  TEST_ASSERT_TRUE(d.ctl().modesUnsaved());
  d.nvs.fail_writes = false;
  d.nvs.fail_key    = Controller::kModesKey;
  d.run_s(301);
  TEST_ASSERT_TRUE(!d.ctl().latchesUnsaved() && d.ctl().modesUnsaved());
  TEST_ASSERT_EQUAL_STRING("On/off and ", reason(d).c_str());
  d.nvs.fail_key = nullptr;
  d.run_s(301);
  TEST_ASSERT_FALSE(d.ctl().modesUnsaved());
  TEST_ASSERT_EQUAL_STRING("", reason(d).c_str());
  const uint32_t done = d.nvs.tried_latch;
  d.run_s(600);
  TEST_ASSERT_EQUAL_UINT32(done, d.nvs.tried_latch);  // nothing owed, no wear
}

// Before a planned restart, whatever the retry interval says. It reports what's still owed.
void test_flush_saves_a_latch() {
  Device d(ControlMode::Manual);
  d.open();
  d.nvs.fail_writes = true;
  latch_uv(d);
  d.run_s(600);
  TEST_ASSERT_FALSE(d.ctl().flush(d.now()));
  d.nvs.fail_writes = false;
  TEST_ASSERT_TRUE(d.ctl().flush(d.now()));
  TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
}

// A retry that falls due during an interlock test waits for its end (FR-UV9).
void test_no_latch_retry_during_a_test() {
  Device d(ControlMode::Auto);
  latch_uv(d);
  d.nvs.fail_writes = true;
  d.ctl().panelClear(d.now());
  d.until_phase(Phase::On);
  d.run_s(1200);  // a retry every 5 min by now
  const uint32_t n = d.nvs.tried_latch;
  d.until([&] { return d.nvs.tried_latch != n; }, 301, "no retry");
  d.run_s(298);
  d.plant.contact_stuck = true;  // the test runs its full 10 s, and fails
  d.off();
  d.until_phase(Phase::Testing, 2);
  const uint32_t at_start = d.nvs.tried_latch;
  uint32_t       ticks    = 0;
  while (d.phase() == Phase::Testing) {
    TEST_ASSERT_EQUAL_UINT32(at_start, d.nvs.tried_latch);
    d.step();
    ++ticks;
  }
  TEST_ASSERT_GREATER_THAN_UINT32(5 * 25, ticks);  // past the time the retry was due
  TEST_ASSERT_TRUE(d.latched(AlertId::InterlockFault));
  TEST_ASSERT_GREATER_THAN_UINT32(at_start, d.nvs.tried_latch);
}

// --- FW-32: the findings of FW-31's review -------------------------------------------------------

alerts::AlertRecord save_failed(Device& d) {
  alerts::AlertRecord r[alerts::kAlertCount];
  const size_t        n = d.fw->reg.snapshot(r, alerts::kAlertCount);
  for (size_t i = 0; i < n; ++i) {
    if (r[i].id == AlertId::SaveFailed) return r[i];
  }
  return alerts::AlertRecord{};
}

// Acknowledged for the lock, it notifies again once a fault latch is at stake.
void test_save_failed_notifies_again_when_its_reason_changes() {
  Device d(ControlMode::Manual);
  d.open();
  d.nvs.fail_writes = true;
  d.ctl().panelLock(true);
  d.run_s(30);
  TEST_ASSERT_TRUE(save_failed(d).active);
  d.ctl().ack(AlertId::SaveFailed, alerts::AckSource::Remote, d.now());
  uint32_t seq = d.fw->reg.notifySeq();
  d.run_s(600);
  TEST_ASSERT_EQUAL_UINT32(seq, d.fw->reg.notifySeq());  // the same reason stays quiet
  d.plant.lamp_ok = false;
  d.until([&] { return d.latched(AlertId::UvFault); }, 60, "no latch");
  d.plant.lamp_ok = true;
  seq = d.fw->reg.notifySeq();
  d.run_s(60);
  alerts::AlertRecord r = save_failed(d);
  TEST_ASSERT_TRUE(r.active && !r.acked);
  TEST_ASSERT_EQUAL_STRING_LEN("Fault latch", r.reason, 11);
  TEST_ASSERT_EQUAL_UINT32(seq + 1, d.fw->reg.notifySeq());

  // Button C acknowledges it along with the clear. The clear isn't saved either.
  seq = d.fw->reg.notifySeq();
  TEST_ASSERT_TRUE(d.ctl().panelClearShown(seq, d.now()));
  d.run_s(600);
  r = save_failed(d);
  TEST_ASSERT_TRUE(r.active && !r.acked);
  TEST_ASSERT_EQUAL_STRING_LEN("Fault clear", r.reason, 11);
  TEST_ASSERT_EQUAL_UINT32(seq + 1, d.fw->reg.notifySeq());
}

// The same fault again, with the clear before it still unsaved.
void test_relatch_after_an_unsaved_clear_says_latch() {
  Device d(ControlMode::Auto);
  latch_uv(d);
  d.run_s(1);
  d.nvs.fail_writes = true;
  d.ctl().panelClear(d.now());
  d.until_phase(Phase::On);
  d.run_s(100);
  TEST_ASSERT_EQUAL_STRING_LEN("Fault clear", save_failed(d).reason, 11);
  d.plant.lamp_ok = false;
  d.until([&] { return d.latched(AlertId::UvFault); }, 60, "no latch");
  d.tick();
  TEST_ASSERT_EQUAL_STRING_LEN("Fault latch", save_failed(d).reason, 11);
}

// Every way to close the valve, swept across the moment a retry falls due. No retry may be written
// while Relay 1 is on and the logic wants it off. A first write of a new change may.
void test_no_retry_ahead_of_a_close() {
  enum class Close { Mains, SystemOff, Panel, Valve };
  uint32_t retries = 0;
  for (const char* key : {storage::LatchStore::kKey, Controller::kModesKey, Controller::kTestKey}) {
    for (Close how : {Close::Mains, Close::SystemOff, Close::Panel, Close::Valve}) {
      Device d(ControlMode::Auto);
      if (key == storage::LatchStore::kKey) latch_uv(d);
      d.run_s(1);
      d.nvs.fail_key = key;
      if (key == storage::LatchStore::kKey) {
        d.ctl().panelClear(d.now());
        d.until_phase(Phase::On);
      } else if (key == Controller::kModesKey) {
        d.open();
        d.ctl().panelLock(true);
      } else {
        d.open();
        d.off();
        d.until([&] { return !d.k1; }, 60, "no test");
        d.ctl().systemCommand(SystemCmd::On, d.now());
        d.until_phase(Phase::On);
      }
      d.run_s(1200);  // a retry every 5 min by now
      uint32_t writes = 0;
      d.nvs.on_write  = [&] { ++writes; };
      d.until([&] { return writes != 0; }, 302, "no retry");
      for (uint32_t ms = 297000; ms < 300600; ms += 200) {  // finer than a tick
        d.nvs.on_write = nullptr;
        d.run_ms(ms);
        uint32_t early = 0;
        const uint32_t rev = d.ctl().interlock().modesRevision();
        d.nvs.on_write = [&] {
          const auto& i = d.ctl().interlock();
          if (d.k1 && !i.outputs().valve_relay && i.modesRevision() == rev) ++early;
        };
        switch (how) {
          case Close::Mains:     d.mains_lost = true; break;
          case Close::SystemOff: d.off(); break;
          case Close::Panel:     d.ctl().panelShutdown(d.now()); break;
          case Close::Valve:     d.ctl().valveCommand(interlock::ValveCmd::Closed, d.now()); break;
        }
        // Up to the relay only: what's written after that holds nothing up.
        d.until([&] { return !d.k1; }, 60, "not closed");
        TEST_ASSERT_EQUAL_UINT32(0, early);
        d.mains_lost   = false;
        d.nvs.on_write = nullptr;
        d.ctl().systemCommand(SystemCmd::On, d.now(), Source::Panel);
        d.until_phase(Phase::On);
        d.run_s(1200);
        writes         = 0;
        d.nvs.on_write = [&] { ++writes; };
        d.until([&] { return writes != 0; }, 302, "retries stopped");
        ++retries;
      }
      d.nvs.on_write = nullptr;
      d.nvs.fail_key = nullptr;
      d.run_s(301);
      TEST_ASSERT_FALSE(d.ctl().latchesUnsaved() || d.ctl().modesUnsaved());
    }
  }
  TEST_ASSERT_EQUAL_UINT32(3 * 4 * 18, retries);
}

// A saved latch, a power cut, and flash that can't be read: closed, and only the panel ends it.
void test_latch_read_error_fails_closed() {
  for (ControlMode m : kModes) {
    for (Kind k : kResets) {
      for (bool had_latch : {false, true}) {
        Device d(m);
        if (had_latch) {
          latch_uv(d);
        } else {
          d.open();
        }
        d.run_s(5);
        d.nvs.read_error = storage::LatchStore::kKey;
        d.boot(k);
        for (AlertId id : kLatches) TEST_ASSERT_TRUE(d.latched(id));
        TEST_ASSERT_FALSE(d.k1);  // a warm reset may still hold UV
        // Written at once: the next boot reads the same, whatever it read this time.
        TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
        d.nvs.read_error = nullptr;
        d.boot(Kind::Cold);
        for (AlertId id : kLatches) TEST_ASSERT_TRUE(d.latched(id));
        d.run_s(300);
        TEST_ASSERT_FALSE(d.k1);
        expect(Result::Rejected, "interlock: uv_fault",
               d.ctl().systemCommand(SystemCmd::On, d.now()));
        d.ctl().panelClear(d.now());
        d.boot(Kind::Cold);
        TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());
        d.open();
      }
    }
  }
}

// NVS that never opened: every latch set, off and unlocked, and it says so.
void test_nvs_that_does_not_open() {
  Device d(ControlMode::Auto);
  d.open();
  d.nvs.dead = true;
  d.boot(Kind::Cold);
  for (AlertId id : kLatches) TEST_ASSERT_TRUE(d.latched(id));
  TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::ConfigReset));
  d.run_s(300);
  d.expect_off();
  TEST_ASSERT_TRUE(d.ctl().latchesUnsaved());
  TEST_ASSERT_TRUE(save_failed(d).active);
  TEST_ASSERT_EQUAL_STRING_LEN("Fault latch", save_failed(d).reason, 11);
}

// "Not found" is still no latch.
void test_brand_new_unit_has_no_latch() {
  Device d(ControlMode::Auto);
  TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());
  TEST_ASSERT_EQUAL(0, d.nvs.data.count(storage::LatchStore::kKey));
}

// The other records: a read error counts as unreadable, never as missing.
void test_read_errors_of_other_records() {
  Device d(ControlMode::Auto);
  d.open();
  d.nvs.read_error = Controller::kModesKey;
  d.boot(Kind::Cold);
  TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::ConfigReset));
  d.run_s(300);
  d.expect_off();

  // A test record that can't be read reads as never run, and isn't written over.
  Device t(ControlMode::Auto);
  t.open();
  t.off();
  t.run_s(10);
  TEST_ASSERT_TRUE(t.result() == TestResult::Passed);
  const auto stored = t.nvs.data[Controller::kTestKey];
  t.nvs.read_error  = Controller::kTestKey;
  t.boot(Kind::Cold);
  t.run_s(10);
  TEST_ASSERT_TRUE(t.result() == TestResult::None);
  TEST_ASSERT_TRUE(stored == t.nvs.data[Controller::kTestKey]);
}

// A clear made before the inputs settle reaches the reset's record, so a second reset can't undo it.
void test_clear_before_the_inputs_settle() {
  for (ControlMode m : kModes) {
    for (Kind k : {Kind::Planned, Kind::Crash}) {
      Device d(m);
      latch_uv(d);
      d.run_s(5);
      d.bus_dead = true;
      d.boot(k);
      d.run_s(2);
      TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
      d.ctl().panelClear(d.now());
      d.run_s(1);
      TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
      d.boot(k);
      TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());

      // Without flash the latch still comes back: there it's on the safe side.
      Device f(m);
      latch_uv(f);
      f.run_s(5);
      f.bus_dead = true;
      f.boot(k);
      f.nvs.fail_writes = true;
      f.ctl().panelClear(f.now());
      f.run_s(1);
      f.boot(k);
      TEST_ASSERT_TRUE(f.latched(AlertId::UvFault));
    }
  }
}

// The retries run before the interlock does, too.
void test_retry_before_the_inputs_settle() {
  Device d(ControlMode::Auto);
  d.open();
  d.nvs.fail_writes = true;
  latch_uv(d);
  d.bus_dead = true;
  d.boot(Kind::Crash);
  TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
  d.run_s(20);
  TEST_ASSERT_TRUE(d.ctl().latchesUnsaved());
  TEST_ASSERT_FALSE(d.snap().started);
  TEST_ASSERT_TRUE(save_failed(d).active);
  d.nvs.fail_writes = false;
  d.run_s(60);
  TEST_ASSERT_FALSE(d.snap().started);
  TEST_ASSERT_FALSE(d.ctl().latchesUnsaved());
  TEST_ASSERT_FALSE(save_failed(d).active);
  d.boot(Kind::Cold);
  TEST_ASSERT_TRUE(d.latched(AlertId::UvFault));
}

// flush() with only a latch owed.
void test_flush_reports_an_unsaved_latch() {
  Device d(ControlMode::Manual);
  latch_uv(d);
  d.run_s(5);
  d.nvs.fail_key = storage::LatchStore::kKey;
  d.ctl().panelClear(d.now());
  TEST_ASSERT_FALSE(d.ctl().modesUnsaved());
  TEST_ASSERT_FALSE(d.ctl().flush(d.now()));
  d.nvs.fail_key = nullptr;
  TEST_ASSERT_TRUE(d.ctl().flush(d.now()));
}

// Written on the first boot, so once it's missing later, it was lost.
void test_missing_modes_record() {
  auto alert = [](Device& d) { return d.fw->reg.listed(AlertId::ConfigReset); };
  Device d(ControlMode::Auto);
  TEST_ASSERT_FALSE(alert(d));  // brand new
  TEST_ASSERT_EQUAL(1, d.nvs.data.count(Controller::kModesKey));
  d.boot(Kind::Cold);
  TEST_ASSERT_FALSE(alert(d));
  for (const char* key : {"cfg", "latch", "iltest", "lamp", "autozero"}) {
    d.nvs.data.clear();
    d.nvs.data[key] = std::vector<uint8_t>(80, 1);  // whatever is in it
    if (std::strcmp(key, "latch") == 0) {
      storage::LatchStore(d.nvs).set(AlertId::UvFault, 5);
    }
    d.boot(Kind::Cold);
    TEST_ASSERT_TRUE_MESSAGE(alert(d), key);
    TEST_ASSERT_FALSE(d.sys().on || d.sys().locked);
    d.boot(Kind::Cold);  // told once
    TEST_ASSERT_FALSE_MESSAGE(alert(d), key);
  }
  d.nvs.data.clear();
  d.boot(Kind::Cold);
  TEST_ASSERT_FALSE(alert(d));  // an erased unit is a new one
}

// --- the command's answers ---------------------------------------------------------------------

void test_system_answers() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.run_s(1);
    expect(Result::Deferred, "uv_min_off_time", d.ctl().systemCommand(SystemCmd::On, d.now()));
    expect(Result::Ignored, "", d.ctl().systemCommand(SystemCmd::On, d.now()));
    TEST_ASSERT_TRUE(d.phase() == Phase::UvWait);
    d.until_phase(Phase::UvWarming);
    d.until_phase(Phase::On);
    d.run_s(5);
    // Off in the minimum times, taken back, and off again.
    const CmdResult r = d.off();
    TEST_ASSERT_TRUE(r.result == Result::Deferred);
    TEST_ASSERT_TRUE(d.phase() == Phase::OffWait);
    TEST_ASSERT_GREATER_THAN_INT32(0, d.sys().phase_s);
    TEST_ASSERT_TRUE(d.ac && d.k1);
    TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now()).result == Result::Accepted);
    d.run_s(200);
    TEST_ASSERT_TRUE(d.ac && d.k1);
    TEST_ASSERT_TRUE(d.result() == TestResult::None);

    // On during the test: UV comes back after its minimum off-time, and then the valve.
    d.plant.contact_stuck = true;
    expect(Result::Accepted, "", d.off());
    d.run_s(2);
    expect(Result::Deferred, "uv_min_off_time", d.ctl().systemCommand(SystemCmd::On, d.now()));
    TEST_ASSERT_TRUE(d.phase() == Phase::Testing);
    d.plant.contact_stuck = false;
    d.run_s(2);
    TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
    d.expect_off();
    d.until_phase(Phase::On);

    // A valve close during a test waits for its end.
    d.run_s(100);
    d.plant.contact_stuck = true;
    d.off();
    d.run_s(1);
    expect(Result::Deferred, "interlock_test", d.ctl().valveCommand(ValveCmd::Closed, d.now()));
    d.plant.contact_stuck = false;
    d.run_s(2);
    d.expect_off();
    TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
  }
  // An `on` during a test that then fails opens nothing.
  Device f(ControlMode::Manual);
  f.open();
  f.plant.contact_stuck = true;
  f.off();
  f.run_s(1);
  f.ctl().systemCommand(SystemCmd::On, f.now());
  f.run_s(200);
  TEST_ASSERT_TRUE(f.latched(AlertId::InterlockFault));
  TEST_ASSERT_FALSE(f.k1);
}

void test_planned_flag() {
  Device d(ControlMode::Auto);
  d.open();
  TEST_ASSERT_TRUE(d.sys().planned);
  d.mains_lost = true;
  d.run_s(2);
  d.expect_off();
  TEST_ASSERT_FALSE(d.sys().planned);
  d.mains_lost = false;
  d.until_phase(Phase::On);
  TEST_ASSERT_FALSE(d.sys().planned);  // recovery, by itself
  d.boot(Kind::Cold);
  d.until_phase(Phase::On);
  TEST_ASSERT_FALSE(d.sys().planned);
  d.run_s(100);
  d.off();
  d.run_s(3);
  TEST_ASSERT_TRUE(d.sys().planned);
}

// --- operating settings (§4.6a) -----------------------------------------------------------------

void test_settings() {
  using config::Setting;
  using config::SettingChange;
  Device d(ControlMode::Manual);
  d.open();
  auto set = [&](SettingChange c) { return d.ctl().settingCommand(c, d.now()); };
  SettingChange c;
  c.setting = Setting::ControlMode;
  c.value   = static_cast<uint8_t>(ControlMode::Auto);
  expect(Result::Accepted, "", set(c));
  expect(Result::Ignored, "", set(c));
  TEST_ASSERT_TRUE(d.fw->cfg.controlMode() == ControlMode::Auto);
  c.setting = Setting::UvReset;
  c.value   = static_cast<uint8_t>(UvReset::Off);
  expect(Result::Accepted, "", set(c));
  c.setting = Setting::ValveReset;
  c.value   = static_cast<uint8_t>(ValveReset::Hold);
  expect(Result::Accepted, "", set(c));
  c.setting = Setting::Feature;
  c.feature = config::Feature::Pump;
  c.value   = static_cast<uint8_t>(config::FeatureMode::Observe);
  expect(Result::Accepted, "", set(c));
  c.setting = Setting::Spare;
  c.spare   = config::Spare::Relay3;
  c.value   = 1;
  expect(Result::Accepted, "", set(c));
  c.setting = Setting::Alert;
  c.alert   = AlertId::LampAge;
  c.value   = static_cast<uint8_t>(config::AlertNotify::LogOnly);
  expect(Result::Accepted, "", set(c));
  expect(Result::Ignored, "", set(c));
  for (AlertId id : kLatches) {
    c.alert = id;
    expect(Result::Rejected, "requires_panel", set(c));
  }
  d.run_s(5);
  TEST_ASSERT_TRUE(d.ac && d.k1);  // nothing moved
}

// FR-C9: the bench's test result goes with the rest; the lock stays.
void test_data_reset_forgets_the_test() {
  Device d(ControlMode::Manual);
  d.open();
  d.off(Source::Panel);
  d.ctl().panelLock(true);
  d.run_s(3);
  TEST_ASSERT_TRUE(d.result() == TestResult::Passed);
  d.ctl().benchDataReset(d.now());
  d.run_s(1);
  TEST_ASSERT_TRUE(d.result() == TestResult::None);
  d.boot(Kind::Cold);
  TEST_ASSERT_TRUE(d.result() == TestResult::None);
  TEST_ASSERT_TRUE(d.sys().locked);
}

// --- anything at all --------------------------------------------------------------------------

// Random commands, faults, resets and stalls. step() holds the 10 s limit; here: a latch goes only
// by the panel clear, the lock changes only by panelLock(), and while locked no command from HA turns
// on or opens anything that was off. An off, a close and the lock stay through every reset, with flash
// that sometimes can't be written: only a power cut can lose what flash doesn't have.
void fuzz(bool guard, uint32_t seed_base) {
  uint32_t tests = 0, fails = 0, kept = 0, kept_unsaved = 0;
  for (uint32_t seed = 0; seed < 60; ++seed) {
    std::mt19937 rng(seed_base + seed);
    auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    Device d(kModes[pick(2)]);
    d.use_guard = guard;
    d.valve_set = static_cast<ValveReset>(pick(3));
    TestRecord last;
    for (int i = 0; i < 400; ++i) {
      const uint8_t latches = d.ctl().interlock().latchMask();
      const bool    locked  = d.sys().locked;
      const PersistedModes before = d.ctl().interlock().persistedModes();
      const bool    wanted  = d.ctl().interlock().openWanted();
      const bool    unsaved = d.ctl().modesUnsaved();
      const bool    latch_unsaved = d.ctl().latchesUnsaved();
      Kind          kind    = Kind::Cold;
      bool          panel = false, clear = false, lock = false, booted = false;
      const Source  src = pick(4) == 0 ? Source::Panel : Source::Remote;
      switch (pick(22)) {
        case 0: case 1: case 2: case 3:
          d.ctl().systemCommand(static_cast<SystemCmd>(pick(2)), d.now(), src);
          panel = src == Source::Panel;
          break;
        case 4: case 5:
          d.ctl().uvCommand(static_cast<UvCmd>(pick(3)), d.now(), src);
          panel = src == Source::Panel;
          break;
        case 6: case 7:
          d.ctl().valveCommand(static_cast<ValveCmd>(pick(3)), d.now(), src);
          panel = src == Source::Panel;
          break;
        case 8:  if (pick(3) == 0) d.ctl().panelShutdown(d.now()); panel = true; break;
        case 9:  d.ctl().panelEnable(d.now()); panel = true; break;
        case 10: case 11: d.ctl().panelClear(d.now()); clear = true; break;
        case 12: d.plant.contact_stuck = pick(2) == 0; break;
        case 13: if (pick(4) == 0) d.plant.nc_open = !d.plant.nc_open; break;
        case 14: d.plant.fuse_ok = pick(8) != 0; break;
        case 15: d.mains_lost = pick(4) == 0; break;
        case 16: d.plant.lamp_ok = pick(6) != 0; break;
        case 17: if (guard) d.stalled = pick(3) == 0; break;
        case 18: d.ctl().setControlMode(kModes[pick(2)]); d.mode = d.fw->cfg.controlMode(); break;
        case 19: if (pick(3) == 0) kind = kResets[pick(3)], d.boot(kind), booted = true; break;
        case 20: d.ctl().panelLock(pick(2) == 0); lock = true; break;
        case 21: d.nvs.fail_writes = pick(3) == 0; break;
      }
      if (!booted) d.tick();  // as the logic task does, right after the commands
      const bool cut = booted && kind == Kind::Cold;
      if (!clear && !(cut && latch_unsaved)) TEST_ASSERT_EQUAL_HEX8(latches, d.ctl().interlock().latchMask() & latches);
      // Nor does a reset bring back one whose clear was saved.
      if (booted && !latch_unsaved) TEST_ASSERT_EQUAL_HEX8(latches, d.ctl().interlock().latchMask());
      // A reset right after an unlock may find it locked still, never the reverse.
      if (!lock && !booted) TEST_ASSERT_EQUAL(locked, d.sys().locked);
      if (booted && !(cut && unsaved)) {
        const PersistedModes after = d.ctl().interlock().persistedModes();
        if (locked) TEST_ASSERT_TRUE(d.sys().locked);
        if (before.uv == UvMode::Off) TEST_ASSERT_TRUE(after.uv == UvMode::Off);
        if (before.valve == ValveMode::Closed && !before.requested) {
          TEST_ASSERT_TRUE(after.valve == ValveMode::Closed && !after.requested);
        }
        if (locked && before.uv == UvMode::Off) ++(unsaved ? kept_unsaved : kept);
      }
      if (locked && !panel && !booted) {
        const PersistedModes after = d.ctl().interlock().persistedModes();
        if (before.uv == UvMode::Off) TEST_ASSERT_TRUE(after.uv == UvMode::Off);
        if (before.valve != ValveMode::Auto) TEST_ASSERT_TRUE(after.valve != ValveMode::Auto);
        if (!wanted && before.valve != ValveMode::Auto) TEST_ASSERT_FALSE(d.ctl().interlock().openWanted());
      }
      const bool off = d.ctl().interlock().persistedModes().uv == UvMode::Off;
      const bool ac = d.ac, k1 = d.k1;
      const bool any   = d.snap().any_latch;
      const uint32_t n = pick(6) == 0 ? 2500 : pick(100) + 1;
      bool was_ac = ac, was_k1 = k1;
      for (uint32_t s = 0; s < n; ++s) {
        d.step();
        if (off) TEST_ASSERT_FALSE(d.ac && !was_ac);
        if (off || any) TEST_ASSERT_FALSE(d.k1 && !was_k1);
        TEST_ASSERT_FALSE(d.k1 && !was_k1 && !d.ac);  // never opened without UV
        was_ac = d.ac;
        was_k1 = d.k1;
      }
      const TestRecord t = d.sys().test;
      if (t.unix_s != last.unix_s) {
        ++tests;
        fails += t.result == TestResult::Failed;
      }
      last = t;
    }
  }
  char msg[128];
  std::snprintf(msg, sizeof msg, "%u tests ended, %u failed; locked and off through %u resets, %u unsaved",
                static_cast<unsigned>(tests), static_cast<unsigned>(fails),
                static_cast<unsigned>(kept), static_cast<unsigned>(kept_unsaved));
  TEST_MESSAGE(msg);
  TEST_ASSERT_GREATER_THAN_UINT32(50, tests);
  TEST_ASSERT_GREATER_THAN_UINT32(5, fails);
  TEST_ASSERT_GREATER_THAN_UINT32(20, kept);
  TEST_ASSERT_GREATER_THAN_UINT32(3, kept_unsaved);
}
void test_fuzz_with_stalls() { fuzz(true, 1000); }
void test_fuzz_logic_alone() { fuzz(false, 5000); }  // no HoldGuard: logic keeps the limit itself

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_pass);
  RUN_TEST(test_slow_contact);
  RUN_TEST(test_fail_latches_within_the_limit);
  RUN_TEST(test_di2_stuck_at_ready);
  RUN_TEST(test_protective_causes_end_the_test);
  RUN_TEST(test_no_test_without_cause);
  RUN_TEST(test_restart_waits_for_the_test);
  RUN_TEST(test_stalled_logic);
  RUN_TEST(test_hold_guard_alone);
  RUN_TEST(test_reset_in_every_phase);
  RUN_TEST(test_off_and_lock_survive_everything);
  RUN_TEST(test_remote_on_and_open_are_refused_while_locked);
  RUN_TEST(test_panel_off_just_before_a_reset_holds);
  RUN_TEST(test_lock_moves_nothing_in_any_phase);
  RUN_TEST(test_auto_returns_by_itself_while_locked);
  RUN_TEST(test_latch_clears_only_at_the_panel_locked_or_not);
  RUN_TEST(test_settings_and_spares_work_while_locked);
  RUN_TEST(test_modes_record_version_2);
  RUN_TEST(test_unreadable_modes_record);
  RUN_TEST(test_modes_record_version_1);
  RUN_TEST(test_off_close_and_lock_hold_without_flash);
  RUN_TEST(test_unsaved_off_through_a_power_cut);
  RUN_TEST(test_saved_on_comes_back_without_a_record);
  RUN_TEST(test_which_offs_count);
  RUN_TEST(test_off_before_the_inputs_settle);
  RUN_TEST(test_failed_saves_alert_and_back_off);
  RUN_TEST(test_unsaved_latch_through_resets);
  RUN_TEST(test_unsaved_latch_through_resets_in_a_row);
  RUN_TEST(test_unsaved_clear_through_resets);
  RUN_TEST(test_failed_latch_saves_alert_and_back_off);
  RUN_TEST(test_flush_saves_a_latch);
  RUN_TEST(test_no_latch_retry_during_a_test);
  RUN_TEST(test_save_failed_notifies_again_when_its_reason_changes);
  RUN_TEST(test_relatch_after_an_unsaved_clear_says_latch);
  RUN_TEST(test_no_retry_ahead_of_a_close);
  RUN_TEST(test_latch_read_error_fails_closed);
  RUN_TEST(test_nvs_that_does_not_open);
  RUN_TEST(test_brand_new_unit_has_no_latch);
  RUN_TEST(test_read_errors_of_other_records);
  RUN_TEST(test_clear_before_the_inputs_settle);
  RUN_TEST(test_retry_before_the_inputs_settle);
  RUN_TEST(test_flush_reports_an_unsaved_latch);
  RUN_TEST(test_missing_modes_record);
  RUN_TEST(test_system_answers);
  RUN_TEST(test_planned_flag);
  RUN_TEST(test_settings);
  RUN_TEST(test_data_reset_forgets_the_test);
  RUN_TEST(test_fuzz_with_stalls);
  RUN_TEST(test_fuzz_logic_alone);
  return UNITY_END();
}

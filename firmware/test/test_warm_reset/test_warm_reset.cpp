// SPDX-License-Identifier: MIT
//
// FW-23, FR-A8: relay state through a warm reset. First the saved record and the boot decision
// alone, then the whole model across resets: NVS, the RTC-memory record and the expanders'
// latches persist, everything else is rebuilt, as on the device.

#include <unity.h>

#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/sim_plant.h"
#include "logic/spare_io.h"
#include "logic/warm_reset.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using config::ControlMode;
using config::UvReset;
using config::ValveReset;
using controller::BootReason;
using controller::Controller;
using controller::DiFrame;
using interlock::UvCmd;
using interlock::UvMode;
using interlock::ValveCmd;
using interlock::ValveMode;
using warm::Kind;
using warm::Reason;
using warm::UvDid;
using warm::ValveDid;

namespace {

constexpr int64_t kT0 = 1800000000;

constexpr config::Spare kSpareRelays[] = {config::Spare::Relay2, config::Spare::Relay3,
                                          config::Spare::Relay4};
// Every combination of K2-K4, as register bits.
constexpr uint8_t kSpareSets[] = {0x00, 0x02, 0x04, 0x06, 0x08, 0x0A, 0x0C, 0x0E};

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

struct Firmware {
  config::Config        cfg;
  alerts::AlertRegistry reg;
  Controller            ctl;
  debounce::Debouncer   di;
  Firmware(FakeNvs& n, ControlMode m, UvReset u, ValveReset v) : ctl(cfg, n, reg) {
    cfg.setControlMode(m);
    cfg.setUvReset(u);
    cfg.setValveReset(v);
  }
};

struct Device {
  FakeNvs     nvs;
  sim::Plant  plant;
  uint8_t     mem[warm::kMemLen] = {};
  bool        ac = false, k1 = false, i2c_ok = true;  // the latches
  uint8_t     spares = 0, want_spares = 0;  // K2-K4's latches, and what `open()` turns on
  ControlMode mode;
  UvReset     uv_set;
  ValveReset  valve_set;
  std::unique_ptr<Firmware> fw;
  warm::Boot  last;
  uint64_t    ms      = 0;  // this boot's clock
  uint64_t    wall_ms = 0;  // the house's
  bool        dead_inputs = false;
  int         uv_drops = 0, valve_drops = 0;

  Device(ControlMode m, UvReset u, ValveReset v, uint8_t sp = 0)
      : want_spares(sp), mode(m), uv_set(u), valve_set(v) {
    boot(Kind::Cold);
  }
  clock::Now now() const {
    return clock::Now{static_cast<uint32_t>(ms / 1000), kT0 + static_cast<int64_t>(wall_ms / 1000),
                      static_cast<uint32_t>(ms)};
  }
  void drive(bool uv, bool valve) {
    uv_drops += ac && !uv;
    valve_drops += k1 && !valve;
    ac = uv;
    k1 = valve;
  }
  // As main.cpp and app/warm_boot.cpp: decide, write off what isn't held, save, start.
  void boot(Kind kind) {
    if (kind == Kind::Cold) {  // a chip reset drops them in hardware
      drive(false, false);
      spares = 0;
    }
    warm::Record r;
    const bool   have = warm::load(mem, &r);
    last = warm::decide(have ? &r : nullptr, kind, warm::Latches{i2c_ok, ac, k1, spares});
    drive(ac && last.start.hold_uv, k1 && last.start.hold_valve);
    spares &= last.hold_spares;
    warm::save(mem, last.record);
    ms = 0;
    fw = std::make_unique<Firmware>(nvs, mode, uv_set, valve_set);
    for (config::Spare s : kSpareRelays) fw->cfg.setSpareEnabled(s, true);
    storage::LoadReport rep{};
    fw->ctl.begin(kind == Kind::Cold      ? BootReason::PowerOn
                  : kind == Kind::Planned ? BootReason::Software
                                          : BootReason::Panic,
                  rep, now(), last);
    io();
  }
  void io() {
    const auto o = fw->ctl.outputs();
    drive(o.uv_power, o.valve_relay);
    spares = fw->ctl.drive().spares;
  }
  void set_spares() {
    for (config::Spare s : kSpareRelays) {
      fw->ctl.spareCommand(s, (want_spares & spare::relay_bit(s)) != 0);
    }
  }
  void step() {
    ms += 40;
    wall_ms += 40;
    const uint8_t raw = plant.inputs(interlock::Outputs{ac, k1}, static_cast<uint32_t>(wall_ms / 1000));
    if (dead_inputs) {
      fw->di.readFailed();
    } else {
      fw->di.sample(raw);
    }
    if (ms % 500 < 40) {
      fw->ctl.tick(DiFrame{fw->di.levels(), fw->di.valid()}, now());
      if (fw->ctl.warmRecordDue()) warm::save(mem, fw->ctl.warmRecord(now()));
    }
    io();
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) step();
  }
  controller::Snapshot snap() const { return fw->ctl.snapshot(now()); }
  bool listed(AlertId id) const { return fw->reg.listed(id); }
  // UV ready and the valve open past its minimum, however the mode gets there.
  void open() {
    run_s(1);
    fw->ctl.uvCommand(UvCmd::On, now());
    if (mode == ControlMode::Auto) {
      fw->ctl.valveCommand(ValveCmd::Auto, now());
    } else {
      fw->ctl.valveCommand(ValveCmd::OpenRequest, now());
    }
    set_spares();
    run_s(600);
    TEST_ASSERT_EQUAL_HEX8(want_spares, spares);
    TEST_ASSERT_TRUE(ac);
    TEST_ASSERT_TRUE(k1);
    uv_drops = valve_drops = 0;
  }
  void expect(UvDid uv, ValveDid valve, Reason why) {
    const auto r = snap().reset;
    TEST_ASSERT_EQUAL_STRING(warm::wire(uv), warm::wire(r.uv));
    TEST_ASSERT_EQUAL_STRING(warm::wire(valve), warm::wire(r.valve));
    TEST_ASSERT_EQUAL_STRING(warm::wire(why), warm::wire(r.reason));
  }
  void expect_all_off(Reason why) {
    TEST_ASSERT_FALSE(ac);
    TEST_ASSERT_FALSE(k1);
    TEST_ASSERT_EQUAL_HEX8(0, spares);
    expect(UvDid::Off, ValveDid::Closed, why);
  }
};

// A record of both relays on, long past every minimum.
warm::Record on_record(ValveReset v = ValveReset::Hold) {
  warm::Record r;
  r.valve_reset          = v;
  r.carry.uv_power       = true;
  r.carry.valve_relay    = true;
  r.carry.uv_mode        = UvMode::On;
  r.carry.valve_mode     = ValveMode::OpenRequest;
  r.carry.request_active = true;
  r.carry.seen_ready     = true;
  r.carry.not_ready      = false;
  r.carry.branch_live    = true;
  r.carry.powered        = true;
  r.carry.power_seen     = true;
  r.carry.uv_on_s        = 100000;
  r.carry.branch_live_s  = 100001;
  r.carry.powered_s      = 5000;
  r.carry.opened_s       = 5001;
  return r;
}
constexpr warm::Latches kBothOn{true, true, true, 0};
constexpr ControlMode   kModes[] = {ControlMode::Manual, ControlMode::Auto};
constexpr Kind          kWarm[]  = {Kind::Planned, Kind::Crash};

}  // namespace

void setUp() {}
void tearDown() {}

// --- the record -----------------------------------------------------------------------------

void test_record_round_trip() {
  uint8_t      mem[warm::kMemLen];
  std::memset(mem, 0xA5, sizeof mem);  // a power loss leaves garbage
  warm::Record r;
  TEST_ASSERT_FALSE(warm::load(mem, &r));
  std::memset(mem, 0, sizeof mem);
  TEST_ASSERT_FALSE(warm::load(mem, &r));

  warm::Record a      = on_record(ValveReset::Close);
  a.uv_reset          = UvReset::Off;
  a.latches           = 0x05;
  a.force_off         = true;
  a.crash_age_s[0]    = 12;
  a.carry.close_unsure = true;
  a.carry.open_hold_s  = 600;
  a.spares             = 0x0A;
  a.carry.locked       = true;
  a.carry.testing      = true;
  a.carry.uv_kept_off  = true;
  warm::save(mem, a);
  TEST_ASSERT_TRUE(warm::load(mem, &r));
  TEST_ASSERT_EQUAL(UvReset::Off, r.uv_reset);
  TEST_ASSERT_EQUAL(ValveReset::Close, r.valve_reset);
  TEST_ASSERT_EQUAL_UINT8(0x05, r.latches);
  TEST_ASSERT_TRUE(r.force_off);
  TEST_ASSERT_EQUAL_UINT32(12, r.crash_age_s[0]);
  TEST_ASSERT_EQUAL_UINT32(warm::kNoCrash, r.crash_age_s[1]);
  TEST_ASSERT_TRUE(r.carry.uv_power && r.carry.valve_relay && r.carry.request_active &&
                   r.carry.seen_ready && r.carry.branch_live && r.carry.powered &&
                   r.carry.power_seen && r.carry.close_unsure);
  TEST_ASSERT_FALSE(r.carry.closed_by_cmd || r.carry.not_ready);
  TEST_ASSERT_EQUAL(UvMode::On, r.carry.uv_mode);
  TEST_ASSERT_EQUAL(ValveMode::OpenRequest, r.carry.valve_mode);
  TEST_ASSERT_EQUAL_UINT32(100000, r.carry.uv_on_s);
  TEST_ASSERT_EQUAL_UINT32(100001, r.carry.branch_live_s);
  TEST_ASSERT_EQUAL_UINT32(5000, r.carry.powered_s);
  TEST_ASSERT_EQUAL_UINT32(5001, r.carry.opened_s);
  TEST_ASSERT_EQUAL_UINT16(600, r.carry.open_hold_s);
  TEST_ASSERT_EQUAL_HEX8(0x0A, r.spares);
  TEST_ASSERT_TRUE(r.carry.locked);
  TEST_ASSERT_TRUE(r.carry.testing);
  TEST_ASSERT_TRUE(r.carry.uv_kept_off);
  TEST_ASSERT_FALSE(r.carry.valve_kept_shut);
  a.carry.uv_kept_off     = false;
  a.carry.valve_kept_shut = true;
  warm::save(mem, a);
  TEST_ASSERT_TRUE(warm::load(mem, &r));
  TEST_ASSERT_TRUE(!r.carry.uv_kept_off && r.carry.valve_kept_shut);
  TEST_ASSERT_TRUE(r.force_off);
  a.spares = 0xFF;  // K1 and the input pins can't get in
  warm::save(mem, a);
  TEST_ASSERT_TRUE(warm::load(mem, &r));
  TEST_ASSERT_EQUAL_HEX8(spare::kRelayBits, r.spares);
}

// A reset part-way through any write leaves the record before it or the new one, never neither.
void test_torn_write_keeps_the_previous_record() {
  for (int start = 1; start <= 2; ++start) {  // tearing either slot
    uint8_t      before[warm::kMemLen] = {};
    warm::Record r;
    for (int i = 0; i < start; ++i) {
      r.carry.uv_on_s = static_cast<uint32_t>(i);
      warm::save(before, r);
    }
    uint8_t after[warm::kMemLen];
    std::memcpy(after, before, sizeof after);
    r.carry.uv_on_s = 77;
    warm::save(after, r);
    for (size_t cut = 0; cut <= warm::kMemLen; ++cut) {
      uint8_t torn[warm::kMemLen];
      std::memcpy(torn, after, cut);
      std::memcpy(torn + cut, before + cut, sizeof torn - cut);
      warm::Record got;
      TEST_ASSERT_TRUE(warm::load(torn, &got));
      TEST_ASSERT_TRUE(got.carry.uv_on_s == 77 ||
                       got.carry.uv_on_s == static_cast<uint32_t>(start - 1));
    }
  }
}

void test_any_flipped_bit_or_version_invalidates() {
  uint8_t good[warm::kMemLen] = {};
  warm::save(good, on_record());
  for (size_t bit = 0; bit < warm::kSlotLen * 8; ++bit) {
    uint8_t mem[warm::kMemLen];
    std::memcpy(mem, good, sizeof mem);
    mem[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    warm::Record r;
    TEST_ASSERT_FALSE(warm::load(mem, &r));
  }
  // Another version with a good checksum, as an OTA could leave: FW-23's was 1,
  // FW-26's 2, FW-27's 3 and FW-30's first 4. Or a K bit that isn't a spare's, or a latch or a lock value that
  // doesn't exist.
  for (auto [at, v] : {std::pair<size_t, uint8_t>{4, 1}, {4, 2}, {4, 3}, {4, 4}, {4, 6}, {42, 0x01}, {42, 0x10},
                       {15, 0x20}, {43, 2}}) {
    uint8_t mem[warm::kMemLen];
    std::memcpy(mem, good, sizeof mem);
    mem[at]            = v;
    const uint32_t crc = storage::crc32(mem, warm::kSlotLen - 4);
    for (int i = 0; i < 4; ++i) mem[warm::kSlotLen - 4 + i] = static_cast<uint8_t>(crc >> (8 * i));
    warm::Record r;
    TEST_ASSERT_FALSE(warm::load(mem, &r));
  }
}

// --- the decision ---------------------------------------------------------------------------

void test_decide_holds_only_with_everything_right() {
  const warm::Record r = on_record();
  warm::Boot         b = warm::decide(&r, Kind::Planned, kBothOn);
  TEST_ASSERT_TRUE(b.start.hold_uv && b.start.hold_valve);
  TEST_ASSERT_EQUAL(Reason::None, b.reason);

  struct Case { const warm::Record* r; Kind k; warm::Latches l; Reason why; };
  warm::Record force = r;
  force.force_off    = true;
  const Case cases[] = {
      {&r, Kind::Cold, kBothOn, Reason::ColdBoot},
      {nullptr, Kind::Cold, kBothOn, Reason::ColdBoot},
      {nullptr, Kind::Planned, kBothOn, Reason::NoRecord},
      {nullptr, Kind::Crash, kBothOn, Reason::NoRecord},
      {&force, Kind::Crash, kBothOn, Reason::NotValidated},
      {&r, Kind::Planned, {false, true, true, 0}, Reason::Mismatch},   // no answer
      {&r, Kind::Planned, {true, false, true, 0}, Reason::Mismatch},   // UV off
      {&r, Kind::Planned, {true, true, false, 0}, Reason::Mismatch},   // valve off
      {&r, Kind::Planned, {true, true, true, 0x08}, Reason::Mismatch},     // K4 on
  };
  for (const Case& c : cases) {
    b = warm::decide(c.r, c.k, c.l);
    TEST_ASSERT_FALSE(b.start.hold_uv || b.start.hold_valve || b.start.resume);
    TEST_ASSERT_EQUAL_STRING(warm::wire(c.why), warm::wire(b.reason));
    TEST_ASSERT_FALSE(b.record.carry.uv_power || b.record.carry.valve_relay ||
                      b.record.carry.request_active || b.record.force_off);
  }
}

// Every setting, latch state and relay state: the valve never holds without UV, with a latch,
// or with a setting other than hold.
void test_decide_invariants() {
  for (int bits = 0; bits < 256; ++bits) {
    for (int vs = 0; vs < 3; ++vs) {
      warm::Record r         = on_record(static_cast<ValveReset>(vs));
      r.uv_reset             = bits & 1 ? UvReset::Hold : UvReset::Off;
      r.carry.uv_power       = bits & 2;
      r.carry.valve_relay    = bits & 4;
      r.carry.request_active = bits & 8;
      r.latches              = bits & 16 ? 1 : 0;
      r.carry.valve_mode     = bits & 32 ? ValveMode::Closed : ValveMode::OpenRequest;
      const warm::Latches l{true, (bits & 64) ? r.carry.uv_power : !r.carry.uv_power,
                            r.carry.valve_relay, 0};
      const warm::Boot b = warm::decide(&r, bits & 128 ? Kind::Crash : Kind::Planned, l);
      if (b.start.hold_uv) {
        TEST_ASSERT_TRUE(l.uv_on && r.carry.uv_power && r.uv_reset == UvReset::Hold);
      }
      if (b.start.hold_valve) {
        TEST_ASSERT_TRUE(b.start.hold_uv && l.valve_on && r.latches == 0 &&
                         r.valve_reset == ValveReset::Hold);
      }
      if (b.start.resume) {
        TEST_ASSERT_TRUE(b.start.hold_uv && r.latches == 0 &&
                         r.valve_reset != ValveReset::Close &&
                         r.carry.valve_mode != ValveMode::Closed);
      }
      // The record to save shows the relays as they're about to be.
      TEST_ASSERT_EQUAL(b.start.hold_uv, b.record.carry.uv_power);
      TEST_ASSERT_EQUAL(b.start.hold_valve, b.record.carry.valve_relay);
    }
  }
}

void test_decide_latch_closes_valve_and_keeps_uv() {
  for (ValveReset v : {ValveReset::Hold, ValveReset::Reopen}) {
    warm::Record r = on_record(v);
    r.latches      = 0x04;
    const auto b   = warm::decide(&r, Kind::Planned, kBothOn);
    TEST_ASSERT_TRUE(b.start.hold_uv);
    TEST_ASSERT_FALSE(b.start.hold_valve || b.start.resume);
    TEST_ASSERT_EQUAL(Reason::Latched, b.reason);
  }
}

void test_crash_count_window_and_planned() {
  auto at = [](uint32_t a0, uint32_t a1, Kind k) {
    warm::Record r   = on_record();
    r.crash_age_s[0] = a0;
    r.crash_age_s[1] = a1;
    return warm::decide(&r, k, kBothOn);
  };
  TEST_ASSERT_TRUE(at(5, 600, Kind::Crash).start.crash_loop);
  TEST_ASSERT_FALSE(at(5, 601, Kind::Crash).start.crash_loop);
  TEST_ASSERT_FALSE(at(5, warm::kNoCrash, Kind::Crash).start.crash_loop);
  const auto p = at(5, 10, Kind::Planned);
  TEST_ASSERT_FALSE(p.start.crash_loop);
  TEST_ASSERT_TRUE(p.start.hold_uv);
  TEST_ASSERT_EQUAL_UINT32(5, p.record.crash_age_s[0]);  // history carries over
  const auto c = at(5, warm::kNoCrash, Kind::Crash);
  TEST_ASSERT_EQUAL_UINT32(0, c.record.crash_age_s[0]);
  TEST_ASSERT_EQUAL_UINT32(5, c.record.crash_age_s[1]);
  TEST_ASSERT_EQUAL_UINT32(warm::kNoCrash, at(5, 10, Kind::Cold).record.crash_age_s[0]);

  uint32_t a[warm::kPriorCrashes] = {600, 10};
  warm::age(a, 1);
  TEST_ASSERT_EQUAL_UINT32(warm::kNoCrash, a[0]);
  TEST_ASSERT_EQUAL_UINT32(11, a[1]);
}

// --- options A, B and C, in both control modes ------------------------------------------------

void test_option_a_both_off() {
  for (ControlMode m : kModes) {
    for (ValveReset v : {ValveReset::Close, ValveReset::Reopen, ValveReset::Hold}) {
      for (Kind k : kWarm) {
        Device d(m, UvReset::Off, v);
        d.open();
        d.boot(k);
        d.expect_all_off(Reason::None);
        d.run_s(700);
        // Manual waits for a command; auto brings both back.
        TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac);
        TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.k1);
      }
    }
  }
}

void test_option_b_holds_uv_and_reopens() {
  for (ControlMode m : kModes) {
    for (Kind k : kWarm) {
      Device d(m, UvReset::Hold, ValveReset::Reopen);
      d.open();
      const auto before = d.snap();
      d.boot(k);
      TEST_ASSERT_TRUE(d.ac);
      TEST_ASSERT_FALSE(d.k1);
      d.expect(UvDid::Held, ValveDid::Reopening, Reason::None);
      d.run_s(25);
      TEST_ASSERT_FALSE(d.k1);  // FR-V6's dwell runs from the boot
      d.run_s(20);
      TEST_ASSERT_TRUE(d.k1);
      d.expect(UvDid::Held, ValveDid::Reopened, Reason::None);
      const auto after = d.snap();
      TEST_ASSERT_EQUAL(before.uv.mode, after.uv.mode);
      TEST_ASSERT_EQUAL(before.valve.mode, after.valve.mode);
      TEST_ASSERT_EQUAL(interlock::UvState::Ready, after.uv.state);
      TEST_ASSERT_EQUAL_UINT32(before.lamp.starts, after.lamp.starts);
      TEST_ASSERT_FALSE(d.listed(AlertId::ValveCloseUnconfirmed));
      TEST_ASSERT_EQUAL(0, d.uv_drops);
      TEST_ASSERT_EQUAL(1, d.valve_drops);
      TEST_ASSERT_FALSE(after.any_latch);
    }
  }
}

void test_option_c_holds_both() {
  for (ControlMode m : kModes) {
    for (Kind k : kWarm) {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      d.boot(k);
      d.expect(UvDid::Held, ValveDid::Held, Reason::None);
      d.run_s(900);
      TEST_ASSERT_TRUE(d.ac && d.k1);
      TEST_ASSERT_EQUAL(0, d.uv_drops);
      TEST_ASSERT_EQUAL(0, d.valve_drops);
      TEST_ASSERT_FALSE(d.snap().any_latch);
      d.expect(UvDid::Held, ValveDid::Held, Reason::None);
    }
  }
}

void test_hold_uv_close_valve() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Close);
  d.open();
  d.boot(Kind::Planned);
  d.expect(UvDid::Held, ValveDid::Closed, Reason::None);
  d.run_s(600);
  TEST_ASSERT_TRUE(d.ac);
  TEST_ASSERT_FALSE(d.k1);
  // Contract §4.0: in auto it opens when the interlock allows, whatever the setting.
  Device a(ControlMode::Auto, UvReset::Hold, ValveReset::Close);
  a.open();
  a.boot(Kind::Planned);
  a.run_s(60);
  TEST_ASSERT_TRUE(a.k1);
}

// A change of setting moves no relay, and the next reset uses it without a save to flash.
void test_setting_change_applies_at_next_reset() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.open();
  d.fw->ctl.setUvReset(UvReset::Off);
  d.run_s(2);
  TEST_ASSERT_TRUE(d.ac && d.k1);
  d.boot(Kind::Planned);
  TEST_ASSERT_FALSE(d.ac || d.k1);
}

void test_request_waiting_for_warmup_survives() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.run_s(1);
  d.fw->ctl.uvCommand(UvCmd::On, d.now());
  d.fw->ctl.valveCommand(ValveCmd::OpenRequest, d.now());
  while (!d.ac) d.step();
  d.run_s(20);  // warming
  const uint32_t starts = d.snap().lamp.starts;
  const int32_t  left   = d.snap().uv.warmup_remaining_s;
  d.boot(Kind::Crash);
  d.run_s(1);
  TEST_ASSERT_INT32_WITHIN(2, left - 1, d.snap().uv.warmup_remaining_s);  // FR-UV3's window goes on
  d.expect(UvDid::Held, ValveDid::Reopening, Reason::None);
  d.run_s(60);
  TEST_ASSERT_TRUE(d.k1);
  TEST_ASSERT_EQUAL_UINT32(starts, d.snap().lamp.starts);
  TEST_ASSERT_EQUAL(0, d.uv_drops);
}

// --- every reason for the relays to go off, on the whole model ---------------------------------

void test_cold_boot_and_bad_records_turn_all_off() {
  for (ControlMode m : kModes) {
    {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      d.boot(Kind::Cold);
      d.expect_all_off(Reason::ColdBoot);
    }
    {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      std::memset(d.mem, 0x5A, sizeof d.mem);
      d.boot(Kind::Planned);
      d.expect_all_off(Reason::NoRecord);
    }
    {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      d.k1 = false;  // something else moved it
      d.boot(Kind::Crash);
      d.expect_all_off(Reason::Mismatch);
    }
    {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      d.i2c_ok = false;
      d.boot(Kind::Crash);
      d.expect_all_off(Reason::Mismatch);
    }
  }
}

void test_validation_timeout_drops_everything() {
  for (ControlMode m : kModes) {
    Device d(m, UvReset::Hold, ValveReset::Hold);
    d.open();
    d.dead_inputs = true;
    d.boot(Kind::Crash);
    d.run_s(9);
    TEST_ASSERT_TRUE(d.ac && d.k1);
    TEST_ASSERT_FALSE(d.fw->ctl.validated());
    d.run_s(2);
    d.expect_all_off(Reason::NotValidated);
    // And it doesn't come back by a second reset.
    d.boot(Kind::Planned);
    TEST_ASSERT_FALSE(d.ac || d.k1);
    d.dead_inputs = false;
    d.run_s(700);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac);
  }
}

// A command that arrives before validation can turn a held relay off, never one on.
void test_no_relay_turns_on_before_validation() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.open();
  d.dead_inputs = true;
  d.boot(Kind::Planned);
  d.fw->ctl.valveCommand(ValveCmd::OpenRequest, d.now());
  d.fw->ctl.panelEnable(d.now());
  d.run_s(9);
  TEST_ASSERT_FALSE(d.k1);
  d.fw->ctl.panelShutdown(d.now());
  d.io();
  TEST_ASSERT_FALSE(d.ac);
}

void test_crash_loop_turns_off_until_a_command() {
  for (ControlMode m : kModes) {
    for (ValveReset v : {ValveReset::Reopen, ValveReset::Hold}) {
      Device d(m, UvReset::Hold, v);
      d.open();
      d.boot(Kind::Crash);
      d.run_s(100);
      d.boot(Kind::Planned);  // doesn't count
      d.run_s(100);
      d.boot(Kind::Crash);
      TEST_ASSERT_TRUE(d.ac);
      d.run_s(100);
      TEST_ASSERT_TRUE(d.ac && d.k1);
      d.boot(Kind::Crash);
      d.expect_all_off(Reason::CrashLoop);
      TEST_ASSERT_TRUE(d.listed(AlertId::UnexpectedReset));
      alerts::AlertRecord recs[8];
      const size_t        n = d.fw->reg.snapshot(recs, 8);
      for (size_t i = 0; i < n && i < 8; ++i) {
        if (recs[i].id == AlertId::UnexpectedReset) {
          TEST_ASSERT_EQUAL(alerts::Severity::Alarm, recs[i].severity);
        }
      }
      d.run_s(900);
      TEST_ASSERT_FALSE(d.ac || d.k1);  // in auto too
      d.boot(Kind::Cold);
      d.run_s(900);
      TEST_ASSERT_FALSE(d.ac || d.k1);  // and through a power cycle
      d.fw->ctl.panelEnable(d.now());
      d.run_s(400);
      TEST_ASSERT_TRUE(d.ac && d.k1);
    }
  }
}

void test_spread_out_crashes_are_not_a_loop() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Hold);
  d.open();
  for (int i = 0; i < 6; ++i) {
    d.boot(Kind::Crash);
    TEST_ASSERT_TRUE(d.ac && d.k1);
    d.run_s(305);
  }
  TEST_ASSERT_EQUAL(0, d.uv_drops);
}

// --- latches ----------------------------------------------------------------------------------

void test_latch_holds_through_every_reset() {
  for (ControlMode m : kModes) {
    for (Kind k : {Kind::Planned, Kind::Crash, Kind::Cold}) {
      Device d(m, UvReset::Hold, ValveReset::Hold);
      d.open();
      d.plant.valve_wire_ok = false;  // FR-V7
      d.run_s(30);
      TEST_ASSERT_TRUE(d.fw->ctl.interlock().latched(AlertId::ValveCircuitFault));
      TEST_ASSERT_TRUE(d.ac);  // a latch never turns UV off
      d.plant.valve_wire_ok = true;
      d.boot(k);
      TEST_ASSERT_EQUAL(k != Kind::Cold, d.ac);
      d.run_s(900);
      TEST_ASSERT_TRUE(d.fw->ctl.interlock().latched(AlertId::ValveCircuitFault));
      TEST_ASSERT_FALSE(d.k1);
    }
  }
}

// The record and flash disagree: whichever has the latch wins.
void test_latch_in_only_one_store() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Hold);
  d.open();
  storage::LatchStore flash(d.nvs);
  flash.load();
  flash.set(AlertId::UvFault, kT0);
  d.boot(Kind::Planned);
  TEST_ASSERT_TRUE(d.ac);
  TEST_ASSERT_FALSE(d.k1);
  d.expect(UvDid::Held, ValveDid::Closed, Reason::Latched);

  Device e(ControlMode::Manual, UvReset::Hold, ValveReset::Hold);
  e.open();
  warm::Record r;
  TEST_ASSERT_TRUE(warm::load(e.mem, &r));
  r.latches = 0x01;  // the flash write failed
  warm::save(e.mem, r);
  e.boot(Kind::Planned);
  TEST_ASSERT_FALSE(e.k1);
  TEST_ASSERT_TRUE(e.fw->ctl.interlock().anyLatch());
  e.expect(UvDid::Held, ValveDid::Closed, Reason::Latched);
  e.boot(Kind::Cold);
  TEST_ASSERT_TRUE(e.fw->ctl.interlock().anyLatch());  // stored now
}

// FR-UV6: ready once, lost during the reset. It latches at once, not after a new warm-up.
void test_ready_lost_in_the_reset_latches() {
  for (ValveReset v : {ValveReset::Reopen, ValveReset::Hold}) {
    Device d(ControlMode::Manual, UvReset::Hold, v);
    d.open();
    d.plant.lamp_ok = false;
    d.boot(Kind::Crash);
    d.run_s(2);
    TEST_ASSERT_TRUE(d.fw->ctl.interlock().latched(AlertId::UvFault));
    TEST_ASSERT_FALSE(d.k1);
  }
}

// --- timers, lamp, early close ------------------------------------------------------------------

void test_lamp_hours_carry_on() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.open();
  d.fw->ctl.flush(d.now());
  const auto before = d.snap().lamp;
  d.boot(Kind::Planned);
  d.run_s(3600);
  const auto after = d.snap().lamp;
  TEST_ASSERT_EQUAL_UINT32(before.starts, after.starts);
  TEST_ASSERT_UINT32_WITHIN(1, before.lamp_h_tenths + 10, after.lamp_h_tenths);
}

// A start is in flash before a reset could hide it.
void test_lamp_start_survives_a_crash() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.run_s(1);
  const uint32_t starts = d.snap().lamp.starts;
  d.fw->ctl.uvCommand(UvCmd::On, d.now());
  while (!d.ac) d.step();
  d.run_s(1);
  d.boot(Kind::Crash);
  TEST_ASSERT_EQUAL_UINT32(starts + 1, d.snap().lamp.starts);
}

// UV's minimum on-time runs from its real power-on.
void test_pending_uv_off_carries_on() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.run_s(1);
  d.fw->ctl.uvCommand(UvCmd::On, d.now());
  while (!d.ac) d.step();
  d.run_s(30);
  d.fw->ctl.uvCommand(UvCmd::Off, d.now());
  d.run_s(1);
  const int32_t left = d.snap().uv.pending_s;
  TEST_ASSERT_GREATER_THAN_INT32(5, left);
  d.boot(Kind::Planned);
  d.run_s(1);
  TEST_ASSERT_INT32_WITHIN(2, left - 1, d.snap().uv.pending_s);
  d.run_s(static_cast<uint32_t>(left) + 2);
  TEST_ASSERT_FALSE(d.ac);
}

// FR-V10 across a reset: an early loss of power warns, a held valve keeps its span.
void test_early_close_by_reset_warns() {
  for (Kind k : {Kind::Crash, Kind::Cold}) {
    for (ValveReset v : {ValveReset::Reopen, ValveReset::Hold}) {
      Device d(ControlMode::Manual, UvReset::Hold, v);
      d.run_s(1);
      d.fw->ctl.uvCommand(UvCmd::On, d.now());
      d.fw->ctl.valveCommand(ValveCmd::OpenRequest, d.now());
      while (!d.k1) d.step();
      d.run_s(20);
      d.boot(k);
      const bool held = k == Kind::Crash && v == ValveReset::Hold;
      TEST_ASSERT_EQUAL(held, d.k1);
      TEST_ASSERT_EQUAL(!held, d.listed(AlertId::ValveCloseUnconfirmed));
      if (held) {
        d.run_s(1);
        d.fw->ctl.valveCommand(ValveCmd::Closed, d.now());
        TEST_ASSERT_INT32_WITHIN(3, 39, d.snap().valve.pending_s);
        // A planned close that's waiting is carried too.
        d.run_s(2);
        d.boot(Kind::Crash);
        TEST_ASSERT_TRUE(d.k1);
        d.run_s(45);
        TEST_ASSERT_FALSE(d.k1);
        TEST_ASSERT_FALSE(d.listed(AlertId::ValveCloseUnconfirmed));
        TEST_ASSERT_EQUAL(interlock::ClosedReason::Command, d.snap().valve.closed_reason);
      } else {
        d.boot(Kind::Crash);  // before the first tick: the warning isn't lost
        TEST_ASSERT_TRUE(d.listed(AlertId::ValveCloseUnconfirmed));
      }
    }
  }
}

// A second reset before the first tick: option B still reopens, with UV never dropped.
void test_reset_again_before_first_tick() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.open();
  d.boot(Kind::Planned);
  d.boot(Kind::Planned);
  d.boot(Kind::Crash);
  d.run_s(60);
  TEST_ASSERT_TRUE(d.ac && d.k1);
  TEST_ASSERT_EQUAL(0, d.uv_drops);
  TEST_ASSERT_FALSE(d.snap().any_latch);
}

// `reopening` ends as `closed` when a command cancels the request.
void test_reopening_cancelled_reports_closed() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen);
  d.open();
  d.boot(Kind::Planned);
  d.run_s(2);
  d.fw->ctl.valveCommand(ValveCmd::Closed, d.now());
  d.run_s(60);
  TEST_ASSERT_FALSE(d.k1);
  d.expect(UvDid::Held, ValveDid::Closed, Reason::None);
}

// --- spare relays (FR-A9, FW-26) -----------------------------------------------------------------

// decide() over every record and latch state of K2-K4, with each setting and UV state: a match
// holds them as they were, anything else turns every relay off.
void test_decide_spares_table() {
  for (uint8_t saved : kSpareSets) {
    for (uint8_t found : kSpareSets) {
      for (int bits = 0; bits < 16; ++bits) {
        warm::Record r      = on_record();
        r.spares            = saved;
        r.uv_reset          = bits & 1 ? UvReset::Hold : UvReset::Off;
        r.carry.uv_power    = bits & 2;
        r.carry.valve_relay = (bits & 2) && (bits & 4);
        r.latches           = bits & 8 ? 1 : 0;
        for (Kind k : kWarm) {
          const auto b = warm::decide(
              &r, k, warm::Latches{true, r.carry.uv_power, r.carry.valve_relay, found});
          TEST_ASSERT_EQUAL_HEX8(saved == found ? saved : 0, b.hold_spares);
          TEST_ASSERT_EQUAL_HEX8(b.hold_spares, b.record.spares);
          TEST_ASSERT_EQUAL(b.start.hold_uv || b.hold_spares != 0, b.held());
          if (saved != found) {
            TEST_ASSERT_FALSE(b.start.hold_uv || b.start.hold_valve || b.start.resume);
            TEST_ASSERT_EQUAL(Reason::Mismatch, b.reason);
          } else {
            // A spare changes nothing about UV or the valve.
            warm::Record z = r;
            z.spares       = 0;
            const auto n   = warm::decide(
                &z, k, warm::Latches{true, r.carry.uv_power, r.carry.valve_relay, 0});
            TEST_ASSERT_EQUAL(n.start.hold_uv, b.start.hold_uv);
            TEST_ASSERT_EQUAL(n.start.hold_valve, b.start.hold_valve);
            TEST_ASSERT_EQUAL(n.start.resume, b.start.resume);
            TEST_ASSERT_EQUAL(n.reason, b.reason);
          }
        }
        // Every other way to lose the relays loses these too.
        const warm::Latches l{true, r.carry.uv_power, r.carry.valve_relay, saved};
        warm::Latches       dead = l;
        dead.ok                  = false;
        warm::Record force = r, loop = r;
        force.force_off     = true;
        loop.crash_age_s[0] = loop.crash_age_s[1] = 1;
        for (const auto& b :
             {warm::decide(&r, Kind::Cold, l), warm::decide(nullptr, Kind::Planned, l),
              warm::decide(&r, Kind::Planned, dead), warm::decide(&force, Kind::Crash, l),
              warm::decide(&loop, Kind::Crash, l)}) {
          TEST_ASSERT_FALSE(b.held());
          TEST_ASSERT_EQUAL_HEX8(0, b.record.spares);
        }
      }
    }
  }
}

// Options A, B and C on the whole model, with each spare on and off.
void test_spares_hold_through_every_option() {
  struct { UvReset u; ValveReset v; } const options[] = {{UvReset::Off, ValveReset::Close},
                                                         {UvReset::Hold, ValveReset::Reopen},
                                                         {UvReset::Hold, ValveReset::Hold}};
  for (uint8_t sp : kSpareSets) {
    for (const auto& o : options) {
      for (Kind k : kWarm) {
        Device d(ControlMode::Manual, o.u, o.v, sp);
        d.open();
        d.boot(k);
        TEST_ASSERT_EQUAL_HEX8(sp, d.spares);
        TEST_ASSERT_EQUAL(o.u == UvReset::Hold, d.ac);
        TEST_ASSERT_EQUAL(o.v == ValveReset::Hold, d.k1);
        d.boot(k);  // again, before the first tick
        for (int i = 0; i < 60 * 25; ++i) {
          d.step();
          TEST_ASSERT_EQUAL_HEX8(sp, d.spares);
        }
        TEST_ASSERT_EQUAL(o.u == UvReset::Hold, d.ac);
        TEST_ASSERT_EQUAL(o.u == UvReset::Hold, d.k1);
      }
    }
  }
}

// With UV and the valve off, a spare alone is held, and validated like the rest.
void test_spares_alone() {
  for (uint8_t sp : kSpareSets) {
    if (sp == 0) continue;
    Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Reopen, sp);
    d.run_s(1);
    d.set_spares();
    d.run_s(2);
    d.boot(Kind::Planned);
    TEST_ASSERT_TRUE(d.last.held());
    TEST_ASSERT_EQUAL_HEX8(sp, d.spares);
    d.run_s(5);
    TEST_ASSERT_EQUAL_HEX8(sp, d.spares);
    TEST_ASSERT_FALSE(d.ac || d.k1);
    d.dead_inputs = true;
    d.boot(Kind::Planned);
    d.run_s(9);
    TEST_ASSERT_EQUAL_HEX8(sp, d.spares);
    d.run_s(2);
    d.expect_all_off(Reason::NotValidated);
    d.dead_inputs = false;
    d.run_s(5);
    TEST_ASSERT_EQUAL_HEX8(0, d.spares);  // until commanded
  }
}

// Each way the relays go off, on the whole model, with each spare on and off.
void test_spares_go_off_with_the_rest() {
  for (uint8_t sp : kSpareSets) {
    auto fresh = [&] {
      auto d = std::make_unique<Device>(ControlMode::Manual, UvReset::Hold, ValveReset::Hold, sp);
      d->open();
      return d;
    };
    auto d = fresh();
    d->boot(Kind::Cold);
    d->expect_all_off(Reason::ColdBoot);

    d = fresh();
    std::memset(d->mem, 0x5A, sizeof d->mem);
    d->boot(Kind::Planned);
    d->expect_all_off(Reason::NoRecord);

    for (config::Spare s : kSpareRelays) {  // one spare moved by something else
      d = fresh();
      d->spares ^= spare::relay_bit(s);
      d->boot(Kind::Crash);
      d->expect_all_off(Reason::Mismatch);
    }

    d              = fresh();
    d->dead_inputs = true;
    d->boot(Kind::Crash);
    d->run_s(11);
    d->expect_all_off(Reason::NotValidated);

    d = fresh();
    for (int i = 0; i < 2; ++i) {
      d->boot(Kind::Crash);
      TEST_ASSERT_EQUAL_HEX8(sp, d->spares);
      d->run_s(5);
    }
    d->boot(Kind::Crash);
    d->expect_all_off(Reason::CrashLoop);
    d->run_s(60);
    TEST_ASSERT_EQUAL_HEX8(0, d->spares);
  }
}

// A safety latch closes the valve and leaves a spare alone.
void test_latch_leaves_spares() {
  Device d(ControlMode::Manual, UvReset::Hold, ValveReset::Hold, 0x0A);
  d.open();
  d.plant.valve_wire_ok = false;
  d.run_s(30);
  TEST_ASSERT_TRUE(d.snap().any_latch);
  TEST_ASSERT_EQUAL_HEX8(0x0A, d.spares);
  d.boot(Kind::Crash);
  d.run_s(5);
  TEST_ASSERT_FALSE(d.k1);
  TEST_ASSERT_TRUE(d.ac);
  TEST_ASSERT_EQUAL_HEX8(0x0A, d.spares);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_record_round_trip);
  RUN_TEST(test_torn_write_keeps_the_previous_record);
  RUN_TEST(test_any_flipped_bit_or_version_invalidates);
  RUN_TEST(test_decide_holds_only_with_everything_right);
  RUN_TEST(test_decide_invariants);
  RUN_TEST(test_decide_latch_closes_valve_and_keeps_uv);
  RUN_TEST(test_crash_count_window_and_planned);
  RUN_TEST(test_option_a_both_off);
  RUN_TEST(test_option_b_holds_uv_and_reopens);
  RUN_TEST(test_option_c_holds_both);
  RUN_TEST(test_hold_uv_close_valve);
  RUN_TEST(test_setting_change_applies_at_next_reset);
  RUN_TEST(test_request_waiting_for_warmup_survives);
  RUN_TEST(test_cold_boot_and_bad_records_turn_all_off);
  RUN_TEST(test_validation_timeout_drops_everything);
  RUN_TEST(test_no_relay_turns_on_before_validation);
  RUN_TEST(test_crash_loop_turns_off_until_a_command);
  RUN_TEST(test_spread_out_crashes_are_not_a_loop);
  RUN_TEST(test_latch_holds_through_every_reset);
  RUN_TEST(test_latch_in_only_one_store);
  RUN_TEST(test_ready_lost_in_the_reset_latches);
  RUN_TEST(test_lamp_hours_carry_on);
  RUN_TEST(test_lamp_start_survives_a_crash);
  RUN_TEST(test_pending_uv_off_carries_on);
  RUN_TEST(test_early_close_by_reset_warns);
  RUN_TEST(test_reset_again_before_first_tick);
  RUN_TEST(test_reopening_cancelled_reports_closed);
  RUN_TEST(test_decide_spares_table);
  RUN_TEST(test_spares_hold_through_every_option);
  RUN_TEST(test_spares_alone);
  RUN_TEST(test_spares_go_off_with_the_rest);
  RUN_TEST(test_latch_leaves_spares);
  return UNITY_END();
}

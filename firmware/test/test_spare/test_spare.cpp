// SPDX-License-Identifier: MIT
//
// FW-26: the spare relays and inputs alone (FR-A9, FR-DI4), then in the controller: every command
// against K1 and the AC relay, the enable settings, and that nothing turns on before validation.

#include <unity.h>

#include <cstring>
#include <initializer_list>
#include <string>

#include "comms/commands.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/spare_io.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using config::Spare;
using controller::Controller;
using controller::DiFrame;
using interlock::Result;

namespace {

constexpr Spare kRelays[] = {Spare::Relay2, Spare::Relay3, Spare::Relay4};
constexpr Spare kInputs[] = {Spare::Input6, Spare::Input7, Spare::Input8};

class NoNvs : public storage::Backend {
 public:
  bool read(const char*, uint8_t*, size_t, size_t* len) override {
    *len = 0;
    return false;
  }
  bool write(const char*, const uint8_t*, size_t) override { return true; }
  bool erase(const char*) override { return true; }
};

struct Unit {
  NoNvs                 nvs;
  config::Config        cfg;
  alerts::AlertRegistry reg;
  Controller            ctl{cfg, nvs, reg};
  uint32_t              s = 0;

  explicit Unit(const warm::Boot& boot = warm::Boot{}, uint8_t enabled = 0) {
    for (size_t i = 0; i < config::kSpareCount; ++i) {
      cfg.setSpareEnabled(static_cast<Spare>(i), enabled >> i & 1);
    }
    ctl.begin(controller::BootReason::Software, storage::LoadReport{}, now(), boot);
  }
  clock::Now now() const { return clock::Now{s, 0}; }
  // Branch live, UV not ready: a healthy system at rest. The rest of `levels` is the test's.
  void tick(uint8_t levels = controller::kDiBranch | controller::kDiNotReady,
            uint8_t valid  = 0xFF) {
    ++s;
    ctl.tick(DiFrame{levels, valid}, now());
  }
};

bool same(const interlock::Outputs& a, const interlock::Outputs& b) {
  return a.uv_power == b.uv_power && a.valve_relay == b.valve_relay;
}

}  // namespace

void setUp() {}
void tearDown() {}

// K1's bit is the interlock's, whatever the spares hold, and the spares never reach past K4.
void test_k1_bit_comes_only_from_the_interlock() {
  for (int m = 0; m < 256; ++m) {
    const auto spares = static_cast<uint8_t>(m);
    TEST_ASSERT_EQUAL_HEX8(spares & 0x0E, spare::dc_mask(false, spares));
    TEST_ASSERT_EQUAL_HEX8((spares & 0x0E) | 0x01, spare::dc_mask(true, spares));
  }
}

void test_bits() {
  uint8_t relays = 0, inputs = 0;
  for (Spare s : kRelays) {
    TEST_ASSERT_EQUAL(0, spare::input_bit(s));
    relays |= spare::relay_bit(s);
  }
  for (Spare s : kInputs) {
    TEST_ASSERT_EQUAL(0, spare::relay_bit(s));
    inputs |= spare::input_bit(s);
  }
  TEST_ASSERT_EQUAL_HEX8(spare::kRelayBits, relays);
  TEST_ASSERT_EQUAL_HEX8(0xE0, inputs);  // DI 6-8: none the interlock or a feature reads
  TEST_ASSERT_EQUAL(0, inputs & (controller::kDiInterlock | controller::kDiMains |
                                 controller::kDiPump));
  for (int i = static_cast<int>(Spare::Count); i < 256; ++i) {
    TEST_ASSERT_EQUAL(0, spare::relay_bit(static_cast<Spare>(i)));
    TEST_ASSERT_EQUAL(0, spare::input_bit(static_cast<Spare>(i)));
  }
}

// A value no topic can produce still reaches nothing.
void test_only_relays_2_to_4_take_a_command() {
  config::Config cfg;
  for (size_t i = 0; i < config::kSpareCount; ++i) cfg.setSpareEnabled(static_cast<Spare>(i), true);
  spare::Relays r(cfg);
  for (int i = 0; i < 256; ++i) {
    const auto s = static_cast<Spare>(i);
    const bool relay = s == Spare::Relay2 || s == Spare::Relay3 || s == Spare::Relay4;
    const auto res   = r.command(s, true);
    TEST_ASSERT_EQUAL(relay ? Result::Accepted : Result::Rejected, res.result);
    TEST_ASSERT_EQUAL_HEX8(spare::relay_bit(s), r.on());
    r.allOff();
  }
}

// From the topic to the register: each command moves its own bit, and never K1 or UV.
void test_every_command_against_k1_and_the_ac_relay() {
  for (const char* t : {"cmd/relay2", "cmd/relay3", "cmd/relay4"}) {
    for (int held = 0; held < 2; ++held) {  // UV and the valve off, then both on
      warm::Boot b;
      if (held) {
        b.start.hold_uv = b.start.hold_valve = b.start.resume = true;
        b.start.carry.uv_power = b.start.carry.valve_relay = true;
        b.start.carry.uv_mode      = interlock::UvMode::On;
        b.start.carry.valve_mode   = interlock::ValveMode::OpenRequest;
        b.start.carry.seen_ready   = true;
        b.start.carry.branch_live  = true;
        b.start.carry.powered      = true;
        b.start.carry.power_seen   = true;
        b.start.carry.uv_on_s      = 9000;
        b.start.carry.opened_s     = 5000;
        b.start.carry.powered_s    = 5000;
        b.start.carry.branch_live_s = 9000;
      }
      const uint8_t di = held ? controller::kDiBranch | controller::kDiV12
                              : controller::kDiBranch | controller::kDiNotReady;
      Unit u(b, 0x3F);
      u.tick(di);
      const auto before = u.ctl.outputs();
      TEST_ASSERT_EQUAL(held, before.uv_power);
      TEST_ASSERT_EQUAL(held, before.valve_relay);
      for (const char* p : {"on", "off"}) {
        comms::ConfigSet set;
        const auto in = comms::validate(t, reinterpret_cast<const uint8_t*>(p), std::strlen(p), false, &set);
        TEST_ASSERT_EQUAL(comms::Action::SpareRelay, in.action);
        TEST_ASSERT_EQUAL(Result::Accepted, u.ctl.spareCommand(in.spare, in.arg != 0).result);
        TEST_ASSERT_EQUAL(Result::Ignored, u.ctl.spareCommand(in.spare, in.arg != 0).result);
        for (int i = 0; i < 20; ++i) {
          const auto    d    = u.ctl.drive();
          const uint8_t want = in.arg ? spare::relay_bit(in.spare) : 0;
          TEST_ASSERT_TRUE(same(before, d.safety));
          TEST_ASSERT_EQUAL_HEX8(want | (held ? 0x01 : 0),
                                 spare::dc_mask(d.safety.valve_relay, d.spares));
          u.tick(di);
        }
      }
      TEST_ASSERT_FALSE(u.ctl.snapshot(u.now()).any_latch);
    }
  }
}

void test_disabled_by_default_and_refuses() {
  Unit u;
  u.tick();
  for (Spare s : kRelays) {
    for (bool on : {true, false}) {
      const auto r = u.ctl.spareCommand(s, on);
      TEST_ASSERT_EQUAL(Result::Rejected, r.result);
      TEST_ASSERT_EQUAL_STRING("disabled", r.reason);
    }
  }
  TEST_ASSERT_EQUAL(0, u.ctl.drive().spares);
}

void test_disabling_turns_off_and_enabling_does_not_turn_back_on() {
  Unit u(warm::Boot{}, 0x07);
  u.tick();
  for (Spare s : kRelays) u.ctl.spareCommand(s, true);
  TEST_ASSERT_EQUAL_HEX8(0x0E, u.ctl.drive().spares);
  u.ctl.setSpareEnabled(Spare::Relay3, false);
  TEST_ASSERT_EQUAL_HEX8(0x0A, u.ctl.drive().spares);  // at once, and the others stay
  TEST_ASSERT_EQUAL_HEX8(0x0A, u.ctl.warmRecord(u.now()).spares);
  u.ctl.setSpareEnabled(Spare::Relay3, true);
  u.tick();
  TEST_ASSERT_EQUAL_HEX8(0x0A, u.ctl.drive().spares);
}

// No level on DI 6-8, enabled or not, changes what the interlock does.
void test_spare_inputs_reach_nothing() {
  for (uint8_t en : {uint8_t{0}, uint8_t{0x3F}}) {
    Unit a(warm::Boot{}, en), b(warm::Boot{}, en);
    a.ctl.uvCommand(interlock::UvCmd::On, a.now());
    b.ctl.uvCommand(interlock::UvCmd::On, b.now());
    const uint8_t rest = controller::kDiBranch | controller::kDiNotReady;
    for (int i = 0; i < 700; ++i) {
      a.tick(rest);
      b.tick(static_cast<uint8_t>(rest | (i * 0x20)), static_cast<uint8_t>(0x1F | (i * 0x60)));
      TEST_ASSERT_TRUE(same(a.ctl.outputs(), b.ctl.outputs()));
    }
    TEST_ASSERT_TRUE(a.ctl.outputs().uv_power);
  }
}

// Holding a spare doesn't let UV on early: before validation a relay may only stay on or go off.
void test_held_spare_lets_nothing_on_before_validation() {
  warm::Boot b;
  b.hold_spares = 0x08;
  Unit u(b, 0x07);
  TEST_ASSERT_FALSE(u.ctl.validated());
  TEST_ASSERT_EQUAL_HEX8(0x08, u.ctl.drive().spares);
  u.ctl.uvCommand(interlock::UvCmd::On, u.now());
  u.ctl.valveCommand(interlock::ValveCmd::OpenRequest, u.now());
  u.ctl.panelEnable(u.now());
  u.ctl.spareCommand(Spare::Relay2, true);
  for (int i = 0; i < 8; ++i) {
    u.tick(0, 0);
    TEST_ASSERT_FALSE(u.ctl.outputs().uv_power || u.ctl.outputs().valve_relay);
    TEST_ASSERT_EQUAL_HEX8(0x08, u.ctl.drive().spares);
  }
  u.ctl.spareCommand(Spare::Relay4, false);
  TEST_ASSERT_EQUAL_HEX8(0, u.ctl.drive().spares);  // off takes effect at once
  u.tick();
  TEST_ASSERT_EQUAL_HEX8(0x02, u.ctl.drive().spares);  // and on, once validated
}

// The setting wasn't saved before the reset, or was lost: disabled means off.
void test_held_but_disabled_goes_off() {
  warm::Boot b;
  b.hold_spares = 0x0E;
  Unit u(b, 0x02);
  TEST_ASSERT_EQUAL_HEX8(0x04, u.ctl.drive().spares);
  Unit n(b, 0);
  TEST_ASSERT_EQUAL_HEX8(0, n.ctl.drive().spares);
  TEST_ASSERT_TRUE(n.ctl.validated());  // nothing is held
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_k1_bit_comes_only_from_the_interlock);
  RUN_TEST(test_bits);
  RUN_TEST(test_only_relays_2_to_4_take_a_command);
  RUN_TEST(test_every_command_against_k1_and_the_ac_relay);
  RUN_TEST(test_disabled_by_default_and_refuses);
  RUN_TEST(test_disabling_turns_off_and_enabling_does_not_turn_back_on);
  RUN_TEST(test_spare_inputs_reach_nothing);
  RUN_TEST(test_held_spare_lets_nothing_on_before_validation);
  RUN_TEST(test_held_but_disabled_goes_off);
  return UNITY_END();
}

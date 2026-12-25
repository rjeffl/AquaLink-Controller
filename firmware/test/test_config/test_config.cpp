// SPDX-License-Identifier: MIT
//
// FW-02: config defaults, range-checked setters and local settings (FR-C1; contract §4.6).

#include <unity.h>

#include <string>

#include <cmath>
#include <cstring>
#include <initializer_list>

#include "config/config.h"
#include "logic/diagnostics.h"

using namespace aqualink::config;

void setUp() {}
void tearDown() {}

void test_defaults_match_contract() {
  Config c;
  TEST_ASSERT_EQUAL_UINT32(300, c.u32(Key::UvWarmupTimeoutS));
  TEST_ASSERT_EQUAL_UINT32(900, c.u32(Key::UvMinOnS));
  TEST_ASSERT_EQUAL_UINT32(30, c.u32(Key::ValveDwellS));
  TEST_ASSERT_EQUAL_UINT32(5, c.u32(Key::ValveFaultDebounceS));
  TEST_ASSERT_EQUAL_FLOAT(15.0f, c.real(Key::LpWarnPsi));
  TEST_ASSERT_EQUAL_FLOAT(0.05f, c.real(Key::FlowDeadbandGpm));
  TEST_ASSERT_FALSE(c.flag(Key::Buzzer));
  TEST_ASSERT_FALSE(c.flag(Key::DiagRaw));
  TEST_ASSERT_TRUE(c.controlMode() == ControlMode::Manual);
  TEST_ASSERT_EQUAL_STRING("aqualink", c.deviceId());
  TEST_ASSERT_EQUAL_UINT8(0, c.calibration(0).n);
  TEST_ASSERT_EQUAL_UINT8(0, c.calibration(1).n);
}

void test_commissioning_keys_start_unset() {
  Config c;
  for (Key k : {Key::PumpOnA, Key::PumpOffA, Key::DecayRatePsiMin}) {
    TEST_ASSERT_FALSE(c.isSet(k));
    TEST_ASSERT_TRUE(std::isnan(c.real(k)));
  }
  TEST_ASSERT_TRUE(c.isSet(Key::UvMinOnS));
}

void test_every_default_is_in_range_and_unique_ids() {
  bool seen[64] = {};
  for (size_t i = 0; i < kKeyCount; ++i) {
    Key            k  = static_cast<Key>(i);
    const KeyInfo& ki = info(k);
    TEST_ASSERT_TRUE_MESSAGE(ki.store_id >= 1 && ki.store_id < 64, ki.name);
    TEST_ASSERT_FALSE_MESSAGE(seen[ki.store_id], ki.name);
    seen[ki.store_id] = true;
    if (ki.has_default) TEST_ASSERT_TRUE_MESSAGE(check(k, ki.def) == SetError::Ok, ki.name);
    Key parsed;
    TEST_ASSERT_TRUE(parse_key(ki.name, &parsed));
    TEST_ASSERT_TRUE(parsed == k);
    TEST_ASSERT_TRUE(key_for_store_id(ki.store_id, &parsed));
    TEST_ASSERT_TRUE(parsed == k);
  }
  TEST_ASSERT_EQUAL(49, kKeyCount);
  TEST_ASSERT_EQUAL(aqualink::diagnostics::kTrendMax, static_cast<size_t>(info(Key::PumpTrendN).max));
  // FR-T4: no default, so no alert until it's set.
  Config c;
  TEST_ASSERT_FALSE(c.isSet(Key::UvChamberHighF));
  TEST_ASSERT_TRUE(check(Key::UvChamberHighF, 70) == SetError::Ok);
  TEST_ASSERT_TRUE(check(Key::UvChamberHighF, 160) == SetError::Ok);
  TEST_ASSERT_TRUE(check(Key::UvChamberHighF, 69) == SetError::OutOfRange);
  TEST_ASSERT_TRUE(check(Key::UvChamberHighF, 161) == SetError::OutOfRange);
  Key k = Key::Buzzer;
  TEST_ASSERT_FALSE(parse_key("uv_warmup_timeout", &k));
  TEST_ASSERT_FALSE(key_for_store_id(0, &k));
  TEST_ASSERT_TRUE(k == Key::Buzzer);
}

void test_range_bounds_inclusive() {
  Config c;
  TEST_ASSERT_TRUE(c.set(Key::UvWarmupTimeoutS, 60) == SetError::Ok);
  TEST_ASSERT_TRUE(c.set(Key::UvWarmupTimeoutS, 900) == SetError::Ok);
  TEST_ASSERT_TRUE(c.set(Key::UvWarmupTimeoutS, 59) == SetError::OutOfRange);
  TEST_ASSERT_TRUE(c.set(Key::UvWarmupTimeoutS, 901) == SetError::OutOfRange);
  TEST_ASSERT_EQUAL_UINT32(900, c.u32(Key::UvWarmupTimeoutS));
}

void test_protective_timers_cannot_be_disabled() {
  // No range reaches zero for a debounce, settle time, warm-up timeout or dwell.
  Config c;
  for (Key k : {Key::UvWarmupTimeoutS, Key::UvSenseSettleS, Key::ValveDwellS,
                Key::ValveFaultDebounceS, Key::UvMinOffS, Key::LpHoldS, Key::AiFrozenS}) {
    TEST_ASSERT_TRUE_MESSAGE(c.set(k, 0) == SetError::OutOfRange, info(k).name);
  }
}

void test_wrong_type_rejected() {
  Config c;
  TEST_ASSERT_TRUE(c.set(Key::ValveDwellS, 30.5) == SetError::WrongType);
  TEST_ASSERT_TRUE(c.set(Key::Buzzer, 2) == SetError::WrongType);
  TEST_ASSERT_TRUE(c.set(Key::PDeadbandPsi, NAN) == SetError::WrongType);
  TEST_ASSERT_TRUE(c.set(Key::PDeadbandPsi, INFINITY) == SetError::WrongType);
  TEST_ASSERT_TRUE(c.set(Key::PDeadbandPsi, 0.25) == SetError::Ok);  // Real takes fractions
  TEST_ASSERT_TRUE(c.set(Key::Buzzer, 1) == SetError::Ok);
  TEST_ASSERT_TRUE(c.flag(Key::Buzzer));
  TEST_ASSERT_EQUAL_STRING("malformed", wire(SetError::WrongType));
  TEST_ASSERT_EQUAL_STRING("out_of_range", wire(SetError::CrossKey));
}

void test_cross_key_rules() {
  Config c;
  TEST_ASSERT_TRUE(c.set(Key::LampAlarmD, 300) == SetError::CrossKey);  // below warn 335
  TEST_ASSERT_TRUE(c.set(Key::LampAlarmD, 335) == SetError::Ok);        // equal is allowed
  TEST_ASSERT_TRUE(c.set(Key::LpAlarmPsi, 15) == SetError::CrossKey);   // warn must be >
  TEST_ASSERT_TRUE(c.set(Key::PumpOffA, 5) == SetError::Ok);            // on unset: no rule
  TEST_ASSERT_TRUE(c.set(Key::PumpOnA, 4) == SetError::CrossKey);
  TEST_ASSERT_TRUE(c.set(Key::PumpOnA, 8) == SetError::Ok);
}

void test_batch_is_all_or_nothing() {
  Config   c;
  uint32_t rev = c.revision();
  Change   bad[] = {{Key::ValveDwellS, 45}, {Key::UvMinOnS, 10000}, {Key::Buzzer, 1}};
  size_t   at    = 99;
  TEST_ASSERT_TRUE(c.apply(bad, 3, &at) == SetError::OutOfRange);
  TEST_ASSERT_EQUAL(1, at);
  TEST_ASSERT_EQUAL_UINT32(30, c.u32(Key::ValveDwellS));
  TEST_ASSERT_FALSE(c.flag(Key::Buzzer));
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());
}

void test_batch_checks_cross_rules_on_the_result() {
  Config c;
  // Each value alone breaks a rule; together they hold.
  Change both[] = {{Key::LpWarnPsi, 25}, {Key::LpAlarmPsi, 20}};
  TEST_ASSERT_TRUE(c.set(Key::LpAlarmPsi, 20) == SetError::CrossKey);
  TEST_ASSERT_TRUE(c.apply(both, 2) == SetError::Ok);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, c.real(Key::LpAlarmPsi));
}

void test_revision_tracks_persisted_changes_only() {
  Config   c;
  uint32_t rev = c.revision();
  c.set(Key::DiagRaw, 1);  // not persisted
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());
  c.set(Key::ValveDwellS, 60);
  TEST_ASSERT_EQUAL_UINT32(rev + 1, c.revision());
  c.setControlMode(ControlMode::Manual);  // unchanged
  TEST_ASSERT_EQUAL_UINT32(rev + 1, c.revision());
  c.setControlMode(ControlMode::Auto);
  TEST_ASSERT_EQUAL_UINT32(rev + 2, c.revision());
  TEST_ASSERT_EQUAL_STRING("auto", wire(c.controlMode()));
}

// FR-A8: the defaults are option B.
void test_reset_settings() {
  Config c;
  TEST_ASSERT_TRUE(c.uvReset() == UvReset::Hold);
  TEST_ASSERT_TRUE(c.valveReset() == ValveReset::Reopen);
  const uint32_t rev = c.revision();
  c.setUvReset(UvReset::Hold);
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());
  c.setValveReset(ValveReset::Hold);
  TEST_ASSERT_EQUAL_UINT32(rev + 1, c.revision());
}

void test_device_id_validation() {
  Config c;
  TEST_ASSERT_TRUE(valid_device_id("aqualink"));
  TEST_ASSERT_TRUE(valid_device_id("well_2-a"));
  TEST_ASSERT_TRUE(valid_device_id("abcdefghijklmnopqrstuvwxyz012345"));  // 32
  TEST_ASSERT_FALSE(valid_device_id("abcdefghijklmnopqrstuvwxyz0123456"));
  TEST_ASSERT_FALSE(valid_device_id(""));
  TEST_ASSERT_FALSE(valid_device_id("AquaLink"));
  TEST_ASSERT_FALSE(valid_device_id("a/b"));
  TEST_ASSERT_FALSE(valid_device_id(nullptr));
  TEST_ASSERT_FALSE(c.setDeviceId("a b"));
  TEST_ASSERT_EQUAL_STRING("aqualink", c.deviceId());
  TEST_ASSERT_TRUE(c.setDeviceId("well2"));
  TEST_ASSERT_EQUAL_STRING("well2", c.deviceId());
}

void test_droplet_prefix_validation() {
  Config c;
  TEST_ASSERT_EQUAL_STRING("droplet-49B0", c.dropletPrefix());
  const std::string longest(kDropletPrefixMax, 'x');
  for (const char* ok : {"droplet-49B0", "Droplet_2", "a", longest.c_str()}) {
    TEST_ASSERT_TRUE_MESSAGE(valid_droplet_prefix(ok), ok);
  }
  const uint32_t    rev = c.revision();
  const std::string over(kDropletPrefixMax + 1, 'x');
  for (const char* bad : {"", "a/b", "/a", "a/", "+", "#", "a+", "a#", "a b", "a.b", "a\n", "\xC3\xA9",
                          over.c_str()}) {
    TEST_ASSERT_FALSE_MESSAGE(c.setDropletPrefix(bad), bad);
  }
  TEST_ASSERT_FALSE(c.setDropletPrefix(nullptr));
  TEST_ASSERT_EQUAL_STRING("droplet-49B0", c.dropletPrefix());
  TEST_ASSERT_TRUE(c.setDropletPrefix("droplet-49B0"));
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());  // the same: nothing to save
  TEST_ASSERT_TRUE(c.setDropletPrefix("droplet-12CD"));
  TEST_ASSERT_EQUAL_STRING("droplet-12CD", c.dropletPrefix());
  TEST_ASSERT_EQUAL_UINT32(rev + 1, c.revision());
}

void test_ct_gain() {
  Config c;
  TEST_ASSERT_EQUAL_FLOAT(0.473f, c.ctGain());
  const uint32_t rev = c.revision();
  for (float bad : {NAN, INFINITY, -INFINITY, 0.0f, -0.473f, 0.299f, 0.701f}) {
    TEST_ASSERT_FALSE(c.setCtGain(bad));
  }
  TEST_ASSERT_TRUE(c.setCtGain(0.473f));
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());
  TEST_ASSERT_TRUE(c.setCtGain(0.30f) && c.setCtGain(0.70f));
  TEST_ASSERT_EQUAL_UINT32(rev + 2, c.revision());
  c.reset();
  TEST_ASSERT_EQUAL_FLOAT(0.473f, c.ctGain());
}

void test_calibration_table() {
  Config     c;
  ChannelCal cal{};
  cal.n      = 3;
  cal.pts[0] = {0.5f, 0.0f};
  cal.pts[1] = {2.5f, 50.0f};
  cal.pts[2] = {4.5f, 100.0f};
  TEST_ASSERT_TRUE(c.setCalibration(0, cal));
  TEST_ASSERT_EQUAL_UINT8(3, c.calibration(0).n);
  TEST_ASSERT_EQUAL_FLOAT(50.0f, c.calibration(0).pts[1].psi);

  ChannelCal bad = cal;
  bad.pts[2].volts = 2.5f;  // not rising
  TEST_ASSERT_FALSE(c.setCalibration(1, bad));
  bad            = cal;
  bad.pts[2].psi = 50.0f;  // not rising
  TEST_ASSERT_FALSE(c.setCalibration(1, bad));
  bad   = cal;
  bad.n = kCalMaxPoints + 1;
  TEST_ASSERT_FALSE(c.setCalibration(1, bad));
  TEST_ASSERT_FALSE(c.setCalibration(kCalChannels, cal));
  TEST_ASSERT_EQUAL_UINT8(0, c.calibration(1).n);
}

void test_tunable_table_has_no_local_settings() {
  // FR-C1: control_mode, device_id and calibration aren't reachable as cmd/config keys.
  Key k;
  for (const char* name : {"control_mode", "device_id", "droplet_prefix", "calibration", "cal_p1", "pump_gain", "ct_gain"}) {
    TEST_ASSERT_FALSE_MESSAGE(parse_key(name, &k), name);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults_match_contract);
  RUN_TEST(test_commissioning_keys_start_unset);
  RUN_TEST(test_every_default_is_in_range_and_unique_ids);
  RUN_TEST(test_range_bounds_inclusive);
  RUN_TEST(test_protective_timers_cannot_be_disabled);
  RUN_TEST(test_wrong_type_rejected);
  RUN_TEST(test_cross_key_rules);
  RUN_TEST(test_batch_is_all_or_nothing);
  RUN_TEST(test_batch_checks_cross_rules_on_the_result);
  RUN_TEST(test_revision_tracks_persisted_changes_only);
  RUN_TEST(test_reset_settings);
  RUN_TEST(test_device_id_validation);
  RUN_TEST(test_droplet_prefix_validation);
  RUN_TEST(test_ct_gain);
  RUN_TEST(test_calibration_table);
  RUN_TEST(test_tunable_table_has_no_local_settings);
  return UNITY_END();
}

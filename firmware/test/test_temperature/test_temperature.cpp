// SPDX-License-Identifier: MIT
//
// FW-24: the thermistor conversion, probe and bus faults, the three alerts, calibration and its
// persistence, and the `temperature` feature inside the controller.

#include <unity.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "sensors/temperature.h"
#include "service/console_cmd.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using config::Key;
using temperature::Fault;

namespace {

constexpr size_t kTank = 0, kUv = 1, kAir = 2;

// The AI voltage for a thermistor of `ohm` in the nominal divider.
double mvFor(double ohm, double rail = 5000, double r1 = 1000, double r2 = 10000) {
  return rail * r2 / (r1 + ohm + r2);
}

struct Rig {
  config::Config        cfg;
  alerts::AlertRegistry reg;
  analog::FrontEnd      fe{cfg, reg};
  temperature::Monitor  m{cfg, reg, fe};
  uint32_t              ms = 0, pass = 0;
  bool                  bus  = true;
  double                rail = 5000;
  double                mv[3];

  Rig() { all(77); }
  clock::Now now() const { return clock::Now{ms / 1000, 0}; }
  void       at(size_t i, double f) { mv[i] = mvFor(temperature::ohmAt(static_cast<float>(f))); }
  void       all(double f) {
    for (size_t i = 0; i < 3; ++i) at(i, f);
  }
  void step() {
    ms += 40;
    ++pass;
    if (bus) {
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = 0xFF;
      f.mv[analog::kAiRail] = static_cast<uint16_t>(rail + pass % 2);  // never frozen
      for (size_t i = 0; i < 3; ++i) f.mv[5 + i] = static_cast<uint16_t>(std::lround(mv[i]));
      fe.sample(f);
      m.sample(f);
    }
    if (ms % 500 < 40) {
      fe.tick(ms, now());
      m.tick(ms, now());
    }
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) step();
  }
  temperature::Reading r(size_t i) const { return m.view().p[i]; }
  const alerts::AlertRecord* rec(AlertId id) {
    static alerts::AlertRecord all_[alerts::kAlertCount];
    const size_t               n = reg.snapshot(all_, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (all_[i].id == id) return &all_[i];
    }
    return nullptr;
  }
  bool active(AlertId id) {
    const alerts::AlertRecord* a = rec(id);
    return a != nullptr && a->active;
  }
};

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

std::vector<uint8_t> encode(const config::Config& c) {
  std::vector<uint8_t> out(storage::kMaxConfigBlob);
  out.resize(storage::encode_config(c, out.data(), out.size()));
  return out;
}

storage::LoadReport decode(const std::vector<uint8_t>& b, config::Config& c) {
  return storage::decode_config(b.data(), b.size(), c, storage::kMigrations,
                                storage::kMigrationCount);
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_conversion_against_known_resistances() {
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 77.0f, temperature::fahrenheit(10000));
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 32.0f, temperature::fahrenheit(33000));
  TEST_ASSERT_FLOAT_WITHIN(50, 33600, temperature::ohmAt(32));
  TEST_ASSERT_TRUE(std::isnan(temperature::fahrenheit(0)));
  TEST_ASSERT_TRUE(std::isnan(temperature::fahrenheit(-5)));
  // 10 k through the whole divider: the 1 k series resistor is taken off.
  TEST_ASSERT_FLOAT_WITHIN(1, 10000, temperature::resistance(10.0f / 21, 1000, 10000));

  Rig r;
  r.mv[kTank] = mvFor(10000);
  r.mv[kUv]   = mvFor(33000);
  r.run_s(12);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kTank).f);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 32.0f, r.r(kUv).f);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kAir).f);
  TEST_ASSERT_FLOAT_WITHIN(20, 10000, r.r(kTank).ohm);
}

void test_ratio_cancels_the_rail() {
  Rig r;
  r.rail = 4600;
  for (double& v : r.mv) v = mvFor(10000, 4600);
  r.run_s(12);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kTank).f);
}

void test_reads_unknown_until_ten_seconds_are_averaged() {
  Rig r;
  r.run_s(9);
  for (size_t i = 0; i < 3; ++i) {
    TEST_ASSERT_TRUE(std::isnan(r.r(i).f));
    TEST_ASSERT_TRUE(r.r(i).fault == Fault::None);
  }
  r.run_s(2);
  TEST_ASSERT_FALSE(std::isnan(r.r(kTank).f));
  // The average moves over the window and not at once.
  r.at(kTank, 57);
  r.run_s(5);
  TEST_ASSERT_TRUE(r.r(kTank).f > 62 && r.r(kTank).f < 72);
  r.run_s(7);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 57.0f, r.r(kTank).f);
}

static void probe_fault(double mv, Fault want, const char* reason) {
  Rig r;
  r.run_s(12);
  r.mv[kTank] = mv;
  r.step();
  TEST_ASSERT_TRUE(r.r(kTank).fault == Fault::None);
  r.run_s(2);
  TEST_ASSERT_TRUE(r.r(kTank).fault == want);
  TEST_ASSERT_TRUE(std::isnan(r.r(kTank).f));
  TEST_ASSERT_FALSE(std::isnan(r.r(kAir).f));
  TEST_ASSERT_TRUE(r.active(AlertId::TempProbe));
  TEST_ASSERT_EQUAL_STRING(reason, r.rec(AlertId::TempProbe)->reason);
  TEST_ASSERT_FALSE(r.active(AlertId::FreezeRisk));
  // Back: unknown until a fresh window, then the alert ends.
  r.at(kTank, 77);
  r.run_s(3);
  TEST_ASSERT_TRUE(std::isnan(r.r(kTank).f));
  TEST_ASSERT_TRUE(r.active(AlertId::TempProbe));
  r.run_s(10);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kTank).f);
  TEST_ASSERT_FALSE(r.active(AlertId::TempProbe));
}

void test_open_probe() { probe_fault(0, Fault::Open, "tank open"); }
void test_shorted_probe() { probe_fault(5000 * 10.0 / 11, Fault::Short, "tank short"); }
void test_input_at_the_rail_is_a_short() { probe_fault(5000, Fault::Short, "tank short"); }

void test_two_bad_probes_are_both_named() {
  Rig r;
  r.mv[kTank] = 0;
  r.mv[kAir]  = 5000 * 10.0 / 11;
  r.run_s(5);
  TEST_ASSERT_EQUAL_STRING("tank open, pipe air short", r.rec(AlertId::TempProbe)->reason);
}

void test_a_glitch_is_not_averaged_and_is_no_fault() {
  Rig r;
  r.run_s(12);
  r.mv[kAir] = 0;
  for (int i = 0; i < 10; ++i) r.step();
  r.at(kAir, 77);
  r.run_s(1);
  TEST_ASSERT_TRUE(r.r(kAir).fault == Fault::None);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kAir).f);
}

static void all_unknown(Rig& r, Fault want) {
  for (size_t i = 0; i < 3; ++i) {
    TEST_ASSERT_TRUE(r.r(i).fault == want);
    TEST_ASSERT_TRUE(std::isnan(r.r(i).f));
  }
  TEST_ASSERT_NULL(r.rec(AlertId::TempProbe));
}

void test_bad_rail() {
  Rig r;
  r.run_s(12);
  r.rail = 4000;
  r.run_s(3);
  all_unknown(r, Fault::Rail);
  r.rail = 5000;
  r.run_s(5);
  all_unknown(r, Fault::None);  // no last value
  r.run_s(8);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kTank).f);
}

void test_stale_modbus() {
  Rig r;
  r.run_s(12);
  r.bus = false;
  r.run_s(3);
  all_unknown(r, Fault::Modbus);
  r.bus = true;
  r.run_s(5);
  all_unknown(r, Fault::None);
  r.run_s(8);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 77.0f, r.r(kTank).f);
}

void test_freeze_raises_and_resolves() {
  Rig r;
  r.at(kAir, 35);  // below freeze_f, 40
  r.run_s(35);
  TEST_ASSERT_FALSE(r.active(AlertId::FreezeRisk));  // 10 s to average, then 30 s held
  r.run_s(10);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
  TEST_ASSERT_EQUAL_STRING("pipe air below 40 F", r.rec(AlertId::FreezeRisk)->reason);
  r.at(kTank, 35);
  r.run_s(50);
  TEST_ASSERT_EQUAL_STRING("tank and pipe air below 40 F", r.rec(AlertId::FreezeRisk)->reason);
  r.at(kTank, 77);
  r.at(kAir, 41);  // inside the hysteresis
  r.run_s(120);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
  r.at(kAir, 43);
  r.run_s(50);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
  r.run_s(30);
  TEST_ASSERT_FALSE(r.active(AlertId::FreezeRisk));
}

void test_an_unknown_probe_neither_raises_nor_ends_a_freeze() {
  Rig r;
  r.at(kTank, 35);
  r.run_s(50);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
  r.mv[kTank] = 0;
  r.run_s(200);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
  r.bus = false;
  r.run_s(100);
  TEST_ASSERT_TRUE(r.active(AlertId::FreezeRisk));
}

void test_uv_chamber_never_raises_freeze() {
  Rig r;
  r.at(kUv, 20);
  r.run_s(100);
  TEST_ASSERT_NULL(r.rec(AlertId::FreezeRisk));
}

void test_uv_chamber_hot() {
  Rig r;
  r.at(kUv, 130);
  r.run_s(100);
  TEST_ASSERT_NULL(r.rec(AlertId::UvChamberHot));  // unset
  TEST_ASSERT_TRUE(r.cfg.set(Key::UvChamberHighF, 110) == config::SetError::Ok);
  r.run_s(35);
  TEST_ASSERT_TRUE(r.active(AlertId::UvChamberHot));
  r.at(kUv, 109);  // inside the hysteresis
  r.run_s(100);
  TEST_ASSERT_TRUE(r.active(AlertId::UvChamberHot));
  r.at(kUv, 100);
  r.run_s(80);
  TEST_ASSERT_FALSE(r.active(AlertId::UvChamberHot));
}

void test_stop_resolves_and_comes_back() {
  Rig r;
  TEST_ASSERT_TRUE(r.cfg.set(Key::UvChamberHighF, 110) == config::SetError::Ok);
  r.at(kTank, 35);
  r.at(kUv, 130);
  r.mv[kAir] = 0;
  r.run_s(50);
  for (AlertId id : {AlertId::FreezeRisk, AlertId::UvChamberHot, AlertId::TempProbe}) {
    TEST_ASSERT_TRUE(r.active(id));
  }
  r.m.stop(r.now());
  r.fe.stop(r.now());
  for (AlertId id : {AlertId::FreezeRisk, AlertId::UvChamberHot, AlertId::TempProbe}) {
    TEST_ASSERT_FALSE(r.active(id));
  }
  TEST_ASSERT_TRUE(std::isnan(r.r(kTank).f));
  r.run_s(50);
  for (AlertId id : {AlertId::FreezeRisk, AlertId::UvChamberHot, AlertId::TempProbe}) {
    TEST_ASSERT_TRUE(r.active(id));
  }
}

void test_calibration_changes_the_reading() {
  Rig r;
  r.mv[kTank] = mvFor(temperature::ohmAt(32), 5000, 990, 10150);
  r.run_s(12);
  TEST_ASSERT_TRUE(std::fabs(r.r(kTank).f - 32) > 0.3f);
  // The R2 offered for an ice bath, with R1 as measured, reads 32.
  TEST_ASSERT_TRUE(r.cfg.setProbeCal(kTank, {990, 10000, 0}));
  r.run_s(1);
  TEST_ASSERT_TRUE(r.cfg.setProbeCal(kTank, {990, r.r(kTank).r2_32f, 0}));
  r.run_s(1);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 32.0f, r.r(kTank).f);
  TEST_ASSERT_TRUE(r.cfg.setProbeCal(kTank, {990, 10150, 1.5f}));
  r.run_s(1);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 33.5f, r.r(kTank).f);
  TEST_ASSERT_TRUE(r.cfg.setProbeCal(kTank, {990, r.r(kTank).r2_32f, 1.5f}));
  r.run_s(1);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 32.0f, r.r(kTank).f);
}

void test_invalid_calibration_is_refused() {
  config::Config cfg;
  const uint32_t rev = cfg.revision();
  for (const config::ProbeCal& c :
       {config::ProbeCal{0, 10000, 0}, config::ProbeCal{100, 10000, 0},
        config::ProbeCal{1000, 0, 0}, config::ProbeCal{1000, 30000, 0},
        config::ProbeCal{1000, 10000, 11}, config::ProbeCal{NAN, 10000, 0},
        config::ProbeCal{1000, NAN, 0}, config::ProbeCal{1000, 10000, NAN}}) {
    TEST_ASSERT_FALSE(cfg.setProbeCal(0, c));
  }
  TEST_ASSERT_FALSE(cfg.setProbeCal(3, {1000, 10000, 0}));
  TEST_ASSERT_EQUAL(rev, cfg.revision());
  TEST_ASSERT_FALSE(cfg.probeCalibrated(0));
  TEST_ASSERT_EQUAL_FLOAT(10000, cfg.probeCal(0).r2);
}

void test_calibration_persists_and_is_optional() {
  config::Config a;
  const auto     plain = encode(a);
  TEST_ASSERT_TRUE(a.setProbeCal(2, {995, 10080, -0.5f}));
  config::Config b;
  auto           rep = decode(encode(a), b);
  TEST_ASSERT_FALSE(rep.warn);
  TEST_ASSERT_TRUE(b.probeCalibrated(2));
  TEST_ASSERT_FALSE(b.probeCalibrated(0));
  TEST_ASSERT_EQUAL_FLOAT(10080, b.probeCal(2).r2);
  TEST_ASSERT_EQUAL_FLOAT(-0.5f, b.probeCal(2).offset_f);
  // A record from before FW-24 has none: no config_reset.
  rep = decode(plain, b);
  TEST_ASSERT_FALSE(rep.warn);
  TEST_ASSERT_FALSE(b.probeCalibrated(2));
}

void test_bad_stored_calibration_takes_nominal() {
  config::Config a;
  TEST_ASSERT_TRUE(a.setProbeCal(0, {1000, 10000, 0}));
  auto blob = encode(a);
  // The record is the last one: id, length, 12 bytes. Make R2 zero and mend the CRC.
  std::memset(blob.data() + blob.size() - 8, 0, 4);
  const uint32_t crc = storage::crc32(blob.data() + 12, blob.size() - 12);
  for (int i = 0; i < 4; ++i) blob[8 + i] = static_cast<uint8_t>(crc >> (8 * i));
  config::Config b;
  const auto     rep = decode(blob, b);
  TEST_ASSERT_TRUE(rep.warn);
  TEST_ASSERT_EQUAL(1, rep.defaulted);
  TEST_ASSERT_FALSE(b.probeCalibrated(0));
}

void test_console_commands() {
  auto c = console::parse("cal uv_chamber 995 10020 confirm");
  TEST_ASSERT_TRUE(c.kind == console::Kind::TempCalSet);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL_FLOAT(10020, c.probe.r2);
  TEST_ASSERT_EQUAL_FLOAT(0, c.probe.offset_f);
  c = console::parse("cal pipe_air 995 10020 -0.6 confirm");
  TEST_ASSERT_EQUAL_FLOAT(-0.6f, c.probe.offset_f);
  TEST_ASSERT_TRUE(console::parse("cal tank clear confirm").kind == console::Kind::TempCalClear);
  for (const char* bad :
       {"cal tank 995 10020", "cal tank 995 confirm", "cal tank 0 0 confirm",
        "cal tank 995 abc confirm", "cal tank 995 10020 40 confirm", "cal tank 995 10020x confirm",
        "cal attic 995 10020 confirm", "cal tank 995 10020 0 1 confirm"}) {
    TEST_ASSERT_TRUE_MESSAGE(console::parse(bad).kind == console::Kind::Unknown, bad);
  }
}

void test_show_lines() {
  Rig  r;
  char line[120];
  r.mv[kUv] = 0;
  r.run_s(12);
  TEST_ASSERT_TRUE(temperature::show(r.m.view(), kTank, line, sizeof line));
  TEST_ASSERT_NOT_NULL(std::strstr(line, "tank 77.0 F ratio="));
  TEST_ASSERT_NOT_NULL(std::strstr(line, "r2_for_32F="));
  TEST_ASSERT_TRUE(temperature::show(r.m.view(), kUv, line, sizeof line));
  TEST_ASSERT_NOT_NULL(std::strstr(line, "uv_chamber unknown: open"));
  TEST_ASSERT_FALSE(temperature::show(r.m.view(), 3, line, sizeof line));
}

// In the controller: `off` measures nothing and alerts nothing, comes back, and a bench data
// reset drops the calibration.
void test_controller_feature_and_data_reset() {
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl{cfg, nvs, reg};
  uint32_t               ms = 0;
  auto now = [&] { return clock::Now{ms / 1000, 0}; };
  ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  auto run = [&](uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) {
      ms += 40;
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = 0xFF;
      f.mv[2] = 5000;
      f.mv[5] = f.mv[6] = static_cast<uint16_t>(mvFor(temperature::ohmAt(77)));
      f.mv[7] = static_cast<uint16_t>(mvFor(temperature::ohmAt(30)));
      ctl.analogFrame(f);
      if (ms % 500 < 40) ctl.featureTick(ms, now());
    }
  };
  auto set = [&](config::FeatureMode m) {
    ctl.setFeature(config::Feature::Temperature, m, now());
  };
  run(60);
  TEST_ASSERT_EQUAL(0, reg.listedCount());
  TEST_ASSERT_TRUE(std::isnan(ctl.snapshot(now()).temperature.p[0].f));
  for (config::FeatureMode m : {config::FeatureMode::Observe, config::FeatureMode::On}) {
    set(m);
    run(60);
    TEST_ASSERT_FLOAT_WITHIN(0.2f, 77.0f, ctl.snapshot(now()).temperature.p[0].f);
    TEST_ASSERT_TRUE(reg.listed(AlertId::FreezeRisk));
    set(config::FeatureMode::Off);
    TEST_ASSERT_FALSE(reg.listed(AlertId::FreezeRisk));
    TEST_ASSERT_TRUE(std::isnan(ctl.snapshot(now()).temperature.p[0].f));
  }
  TEST_ASSERT_TRUE(cfg.setProbeCal(0, {995, 10020, 0}));
  TEST_ASSERT_TRUE(ctl.benchDataReset(now()));
  TEST_ASSERT_FALSE(cfg.probeCalibrated(0));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_conversion_against_known_resistances);
  RUN_TEST(test_ratio_cancels_the_rail);
  RUN_TEST(test_reads_unknown_until_ten_seconds_are_averaged);
  RUN_TEST(test_open_probe);
  RUN_TEST(test_shorted_probe);
  RUN_TEST(test_input_at_the_rail_is_a_short);
  RUN_TEST(test_two_bad_probes_are_both_named);
  RUN_TEST(test_a_glitch_is_not_averaged_and_is_no_fault);
  RUN_TEST(test_bad_rail);
  RUN_TEST(test_stale_modbus);
  RUN_TEST(test_freeze_raises_and_resolves);
  RUN_TEST(test_an_unknown_probe_neither_raises_nor_ends_a_freeze);
  RUN_TEST(test_uv_chamber_never_raises_freeze);
  RUN_TEST(test_uv_chamber_hot);
  RUN_TEST(test_stop_resolves_and_comes_back);
  RUN_TEST(test_calibration_changes_the_reading);
  RUN_TEST(test_invalid_calibration_is_refused);
  RUN_TEST(test_calibration_persists_and_is_optional);
  RUN_TEST(test_bad_stored_calibration_takes_nominal);
  RUN_TEST(test_console_commands);
  RUN_TEST(test_show_lines);
  RUN_TEST(test_controller_feature_and_data_reset);
  return UNITY_END();
}

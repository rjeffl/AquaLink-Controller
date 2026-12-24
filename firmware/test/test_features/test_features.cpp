// SPDX-License-Identifier: MIT
//
// FW-25: feature activation (FR-C8), per-alert log-only, the bench data reset (FR-C9) and
// `cmd/config`'s all-or-nothing rule, against the controller with a fake NVS.

#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/features.h"
#include "logic/interlock.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using alerts::Severity;
using config::AlertNotify;
using config::Feature;
using config::FeatureMode;
using config::Key;
using controller::DiFrame;
using features::Gate;

namespace {

constexpr int64_t     kT0      = 1800000000;
constexpr FeatureMode kModes[] = {FeatureMode::Off, FeatureMode::Observe, FeatureMode::On};
constexpr AlertId     kSafety[] = {AlertId::UvFault, AlertId::UvSenseFault,
                                   AlertId::ValveCircuitFault, AlertId::ValveBranchFault,
                                   AlertId::InterlockFault};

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
  FakeNvs&               nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl;
  uint32_t               s = 0;

  explicit Unit(FakeNvs& n) : nvs(n), ctl(cfg, n, reg) {
    ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  }
  clock::Now now() const { return clock::Now{s, kT0 + s}; }
  // Healthy plant: the Viqua is ready once UV has been on, and the valve has 12 V when open.
  void run(uint32_t seconds) {
    for (uint32_t i = 0; i < seconds; ++i) {
      ++s;
      const auto o  = ctl.outputs();
      uint8_t    di = controller::kDiBranch | controller::kDiMains;
      if (!o.uv_power) di |= controller::kDiNotReady;
      if (o.valve_relay) di |= controller::kDiV12;
      ctl.tick(DiFrame{di, 0xFF}, now());
    }
  }
  void open_valve() {
    run(400);
    ctl.uvCommand(interlock::UvCmd::On, now());
    run(60);
    ctl.valveCommand(interlock::ValveCmd::OpenRequest, now());
    run(120);
    TEST_ASSERT_TRUE(ctl.outputs().uv_power);
    TEST_ASSERT_TRUE(ctl.outputs().valve_relay);
  }
};

void set_all(config::Config& c, FeatureMode m) {
  for (size_t i = 0; i < config::kFeatureCount; ++i) c.setFeature(static_cast<Feature>(i), m);
}

bool is_safety(AlertId id) { return alerts::info(id).cls == alerts::AlertClass::Safety; }

bool always_active(AlertId id) {
  return is_safety(id) || id == AlertId::LampAge || id == AlertId::UnexpectedReset ||
         id == AlertId::ConfigReset || id == AlertId::ValveCloseUnconfirmed ||
         id == AlertId::SaveFailed;
}

storage::LoadReport reload(const std::vector<uint8_t>& blob, config::Config& out) {
  return storage::decode_config(blob.data(), blob.size(), out, storage::kMigrations,
                                storage::kMigrationCount);
}

std::vector<uint8_t> encode(const config::Config& c) {
  std::vector<uint8_t> b(storage::kMaxConfigBlob);
  const size_t         n = storage::encode_config(c, b.data(), b.size());
  TEST_ASSERT_GREATER_THAN(0, n);
  b.resize(n);
  return b;
}

// Data offset of a record, or 0.
size_t find(const std::vector<uint8_t>& b, uint8_t id) {
  for (size_t pos = 12; pos + 2 <= b.size(); pos += 2 + b[pos + 1]) {
    if (b[pos] == id) return pos + 2;
  }
  return 0;
}

void fix(std::vector<uint8_t>& b) {
  const size_t payload = b.size() - 12;
  b[6]                 = static_cast<uint8_t>(payload);
  b[7]                 = static_cast<uint8_t>(payload >> 8);
  const uint32_t crc   = storage::crc32(b.data() + 12, payload);
  for (int i = 0; i < 4; ++i) b[8 + i] = static_cast<uint8_t>(crc >> (8 * i));
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- settings -----------------------------------------------------------------------------

void test_default_is_off() {
  config::Config c;
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    TEST_ASSERT_TRUE(c.feature(static_cast<Feature>(i)) == FeatureMode::Off);
    TEST_ASSERT_FALSE(features::measures(c, static_cast<Feature>(i)));
  }
  TEST_ASSERT_TRUE(c.feature(Feature::Count) == FeatureMode::Off);
}

void test_settings_round_trip() {
  config::Config a, b;
  a.setFeature(Feature::Pressure, FeatureMode::On);
  a.setFeature(Feature::Temperature, FeatureMode::Observe);
  a.setAlertNotify(AlertId::PumpDryRun, AlertNotify::Notify);
  a.setAlertNotify(AlertId::LampAge, AlertNotify::LogOnly);
  const auto r = reload(encode(a), b);
  TEST_ASSERT_FALSE(r.warn);
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    TEST_ASSERT_TRUE(a.feature(static_cast<Feature>(i)) == b.feature(static_cast<Feature>(i)));
  }
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    TEST_ASSERT_TRUE(a.alertNotify(static_cast<AlertId>(i)) ==
                     b.alertNotify(static_cast<AlertId>(i)));
  }
}

void test_missing_or_bad_saved_feature_is_off() {
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    const auto     f  = static_cast<Feature>(i);
    const uint8_t  id = static_cast<uint8_t>(120 + i);
    config::Config a;
    set_all(a, FeatureMode::On);
    const auto good = encode(a);
    const size_t at = find(good, id);
    TEST_ASSERT_GREATER_THAN(0, at);

    for (uint8_t bad : {3, 255}) {
      auto b = good;
      b[at]  = bad;
      fix(b);
      config::Config c;
      set_all(c, FeatureMode::On);
      const auto r = reload(b, c);
      TEST_ASSERT_TRUE(r.warn);
      TEST_ASSERT_EQUAL(1, r.defaulted);
      for (size_t j = 0; j < config::kFeatureCount; ++j) {  // only the bad one
        TEST_ASSERT_TRUE(c.feature(static_cast<Feature>(j)) ==
                         (j == i ? FeatureMode::Off : FeatureMode::On));
      }
    }
    auto missing = good;
    missing.erase(missing.begin() + static_cast<long>(at) - 2,
                  missing.begin() + static_cast<long>(at) + 1);
    fix(missing);
    config::Config c;
    TEST_ASSERT_FALSE(reload(missing, c).warn);
    TEST_ASSERT_TRUE(c.feature(f) == FeatureMode::Off);

    auto longer = good;  // the wrong length
    longer[at - 1] = 2;
    longer.insert(longer.begin() + static_cast<long>(at), 2);
    fix(longer);
    TEST_ASSERT_TRUE(reload(longer, c).warn);
    TEST_ASSERT_TRUE(c.feature(f) == FeatureMode::Off);
  }
  // The whole record unreadable.
  config::Config a, c;
  set_all(a, FeatureMode::On);
  set_all(c, FeatureMode::On);
  auto b = encode(a);
  b[20] ^= 0xFF;
  TEST_ASSERT_TRUE(reload(b, c).status == storage::LoadStatus::Reset);
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    TEST_ASSERT_TRUE(c.feature(static_cast<Feature>(i)) == FeatureMode::Off);
  }
}

void test_saved_log_only_for_a_safety_alert_is_refused() {
  config::Config a, c;
  a.setAlertNotify(AlertId::LampAge, AlertNotify::LogOnly);
  auto         b  = encode(a);
  const size_t at = find(b, 106);
  for (uint8_t id : {static_cast<uint8_t>(AlertId::UvFault), static_cast<uint8_t>(250)}) {
    b[at] = id;
    fix(b);
    TEST_ASSERT_TRUE(reload(b, c).warn);
    TEST_ASSERT_FALSE(c.alertLogOnly(AlertId::UvFault));
  }
}

void test_the_largest_config_fits_its_record() {
  config::Config c;
  c.set(Key::PumpOnA, 6);
  c.set(Key::PumpOffA, 3);
  c.set(Key::DecayRatePsiMin, 1);
  c.setDeviceId(std::string(config::kDeviceIdMax, 'x').c_str());
  c.setConsolePass(std::string(config::kConsolePassMax, 'x').c_str());
  config::NetSettings n{};
  std::memset(n.wifi_ssid, 'x', config::kSsidMax);
  std::memset(n.wifi_pass, 'x', config::kSecretMax);
  std::memset(n.mqtt_host, 'x', config::kHostMax);
  std::memset(n.mqtt_user, 'x', config::kUserMax);
  std::memset(n.mqtt_pass, 'x', config::kSecretMax);
  n.mqtt_port = 1883;
  TEST_ASSERT_TRUE(c.setNet(n));
  config::ChannelCal cal{};
  cal.n = config::kCalMaxPoints;
  for (size_t i = 0; i < cal.n; ++i) cal.pts[i] = {static_cast<float>(i), static_cast<float>(i)};
  c.setCalibration(0, cal);
  c.setCalibration(1, cal);
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    c.setAlertNotify(static_cast<AlertId>(i), AlertNotify::LogOnly);
  }
  encode(c);  // asserts that it fits
}

// --- alerts -------------------------------------------------------------------------------

// Every alert at every setting: nothing at off, listed but silent at observe, notified at on.
void test_each_alert_at_each_setting() {
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    const auto id = static_cast<AlertId>(i);
    for (FeatureMode m : kModes) {
      config::Config        c;
      alerts::AlertRegistry reg;
      set_all(c, m);
      if (!is_safety(id)) c.setAlertNotify(id, AlertNotify::Notify);
      features::apply(c, reg, {1, kT0});
      reg.raise(id, Severity::Alarm, "x", {1, kT0});
      const char* w       = alerts::info(id).wire_id;
      const bool  always  = always_active(id);
      const bool  listed  = always || m != FeatureMode::Off;
      const bool  notifies = always || m == FeatureMode::On;
      TEST_ASSERT_EQUAL_MESSAGE(listed, reg.listed(id), w);
      TEST_ASSERT_EQUAL_MESSAGE(notifies ? 1 : 0, reg.notifySeq(), w);
      TEST_ASSERT_EQUAL_MESSAGE(notifies, reg.rollup() != alerts::Rollup::Ok, w);
      reg.resolve(id, {2, kT0});  // a second raise, with a severity rise behind it
      reg.raise(id, Severity::Alarm, "y", {3, kT0});
      TEST_ASSERT_EQUAL_MESSAGE(notifies ? 1 : 0, reg.notifySeq(), w);
    }
  }
}

void test_observe_mutes_even_an_alert_set_to_notify() {
  config::Config        c;
  alerts::AlertRegistry reg;
  c.setFeature(Feature::Pressure, FeatureMode::Observe);
  c.setAlertNotify(AlertId::LowPressure, AlertNotify::Notify);
  features::apply(c, reg, {1, 0});
  reg.raise(AlertId::LowPressure, Severity::Warning, "low", {1, 0});
  reg.raise(AlertId::LowPressure, Severity::Alarm, "lower", {2, 0});  // a severity rise
  TEST_ASSERT_EQUAL(0, reg.notifySeq());
  TEST_ASSERT_TRUE(reg.logOnly(AlertId::LowPressure));
  // Activated with the condition still present: it notifies now.
  c.setFeature(Feature::Pressure, FeatureMode::On);
  features::apply(c, reg, {3, 0});
  TEST_ASSERT_EQUAL(1, reg.notifySeq());
  TEST_ASSERT_TRUE(reg.rollup() == alerts::Rollup::Fault);
  // Off withdraws it.
  c.setFeature(Feature::Pressure, FeatureMode::Off);
  features::apply(c, reg, {4, 0});
  TEST_ASSERT_FALSE(reg.listed(AlertId::LowPressure));
  TEST_ASSERT_TRUE(reg.rollup() == alerts::Rollup::Ok);
  TEST_ASSERT_EQUAL(1, reg.notifySeq());
}

void test_alerts_of_several_features() {
  config::Config c;
  // All of them: the lowest setting decides.
  for (FeatureMode a : kModes) {
    for (FeatureMode b : kModes) {
      c.setFeature(Feature::Pump, a);
      c.setFeature(Feature::Droplet, b);
      const FeatureMode low = a < b ? a : b;
      const Gate want = low == FeatureMode::Off       ? Gate::Drop
                        : low == FeatureMode::Observe ? Gate::LogOnly
                                                      : Gate::Open;
      TEST_ASSERT_TRUE(features::gate(c, AlertId::UnmeteredDraw) == want);
    }
  }
  // Shared hardware: any of them is enough.
  set_all(c, FeatureMode::Off);
  TEST_ASSERT_TRUE(features::gate(c, AlertId::ModbusComm) == Gate::Drop);
  c.setFeature(Feature::Temperature, FeatureMode::Observe);
  TEST_ASSERT_TRUE(features::gate(c, AlertId::ModbusComm) == Gate::LogOnly);
  TEST_ASSERT_TRUE(features::gate(c, AlertId::TransducerRail) == Gate::LogOnly);
  c.setFeature(Feature::Pressure, FeatureMode::On);
  TEST_ASSERT_TRUE(features::gate(c, AlertId::ModbusComm) == Gate::Open);
  // FR-P9 has its fallback: no `pump` needed.
  TEST_ASSERT_TRUE(features::gate(c, AlertId::PressureSwitchTripped) == Gate::Open);
}

void test_log_only_setting_per_alert() {
  FakeNvs nvs;
  Unit    u(nvs);
  u.ctl.setFeature(Feature::Pump, FeatureMode::On, u.now());
  TEST_ASSERT_TRUE(u.reg.logOnly(AlertId::PumpDryRun));  // the catalog's default
  TEST_ASSERT_TRUE(u.ctl.setAlertNotify(AlertId::PumpDryRun, AlertNotify::Notify, u.now()));
  TEST_ASSERT_FALSE(u.reg.logOnly(AlertId::PumpDryRun));  // Phase 3, no new firmware
  TEST_ASSERT_TRUE(u.ctl.setAlertNotify(AlertId::LampAge, AlertNotify::LogOnly, u.now()));
  TEST_ASSERT_TRUE(u.reg.logOnly(AlertId::LampAge));
  TEST_ASSERT_TRUE(u.ctl.setAlertNotify(AlertId::PumpDryRun, AlertNotify::Default, u.now()));
  TEST_ASSERT_TRUE(u.reg.logOnly(AlertId::PumpDryRun));
}

void test_a_safety_alert_cant_be_muted_or_dropped() {
  FakeNvs nvs;
  Unit    u(nvs);
  for (AlertId id : kSafety) {
    for (AlertNotify n : {AlertNotify::Default, AlertNotify::LogOnly, AlertNotify::Notify}) {
      TEST_ASSERT_FALSE(u.ctl.setAlertNotify(id, n, u.now()));
    }
    TEST_ASSERT_FALSE(u.reg.setSuppressed(id, true, u.now()));
    TEST_ASSERT_FALSE(u.cfg.alertLogOnly(id));
    TEST_ASSERT_TRUE(features::gate(u.cfg, id) == Gate::Open);  // every feature is off
    const uint32_t before = u.reg.notifySeq();
    u.reg.raise(id, Severity::Alarm, "x", u.now());
    TEST_ASSERT_EQUAL(before + 1, u.reg.notifySeq());
    // Changing every feature leaves it listed.
    for (FeatureMode m : kModes) {
      for (size_t f = 0; f < config::kFeatureCount; ++f) {
        u.ctl.setFeature(static_cast<Feature>(f), m, u.now());
      }
      TEST_ASSERT_TRUE(u.reg.listed(id));
    }
  }
}

// --- isolation from the interlock ---------------------------------------------------------

// Every combination of the five settings, with a mains loss asked for throughout: the relays
// move only with `mains` at `on`.
void test_only_mains_on_moves_a_relay() {
  for (int combo = 0; combo < 243; ++combo) {
    FakeNvs nvs;
    Unit    u(nvs);
    u.open_valve();
    int  c        = combo;
    bool mains_on = false;
    for (size_t f = 0; f < config::kFeatureCount; ++f, c /= 3) {
      u.ctl.setFeature(static_cast<Feature>(f), kModes[c % 3], u.now());
      if (static_cast<Feature>(f) == Feature::Mains) mains_on = kModes[c % 3] == FeatureMode::On;
    }
    TEST_ASSERT_TRUE(u.ctl.outputs().valve_relay);  // the setting alone moves nothing
    u.ctl.requestMainsLoss(true);
    u.run(5);
    TEST_ASSERT_EQUAL(!mains_on, u.ctl.outputs().valve_relay);
    TEST_ASSERT_EQUAL(!mains_on, u.ctl.outputs().uv_power);
    TEST_ASSERT_FALSE(u.ctl.interlock().anyLatch());
  }
}

// --- bench data reset (FR-C9) -------------------------------------------------------------

void test_data_reset_clears_bench_data_only() {
  FakeNvs nvs;
  Unit    u(nvs);
  u.open_valve();
  config::ChannelCal cal{};
  cal.n      = 2;
  cal.pts[0] = {0.5f, 0.0f};
  cal.pts[1] = {4.5f, 100.0f};
  u.cfg.setCalibration(0, cal);
  u.cfg.setCalibration(1, cal);
  u.cfg.set(Key::ValveDwellS, 77);
  u.cfg.setDeviceId("bench-1");
  u.cfg.setDropletPrefix("droplet-12CD");
  u.cfg.setCtGain(0.5f);
  u.cfg.setConsolePass("password1");
  u.cfg.setFeature(Feature::Pressure, FeatureMode::Observe);
  u.cfg.setAlertNotify(AlertId::LampAge, AlertNotify::LogOnly);
  u.ctl.lampReplaced(u.now());
  u.run(4000);
  const auto modes  = nvs.data["modes"];
  auto       before = u.ctl.snapshot(u.now());
  TEST_ASSERT_GREATER_THAN(0, before.lamp.hours_s);

  TEST_ASSERT_TRUE(u.ctl.benchDataReset(u.now()));
  const auto s = u.ctl.snapshot(u.now());
  TEST_ASSERT_EQUAL(0, u.cfg.calibration(0).n);
  TEST_ASSERT_EQUAL(0, u.cfg.calibration(1).n);
  TEST_ASSERT_EQUAL(0, s.lamp.hours_s);
  TEST_ASSERT_EQUAL(0, s.lamp.starts);
  TEST_ASSERT_EQUAL(0, s.lamp.lamp_d);
  TEST_ASSERT_EQUAL(0, s.lamp.replaced_unix_s);

  TEST_ASSERT_EQUAL(77, u.cfg.u32(Key::ValveDwellS));
  TEST_ASSERT_EQUAL_STRING("bench-1", u.cfg.deviceId());
  TEST_ASSERT_EQUAL_STRING("droplet-12CD", u.cfg.dropletPrefix());
  TEST_ASSERT_EQUAL_FLOAT(0.5f, u.cfg.ctGain());  // not in FR-C9's list
  TEST_ASSERT_EQUAL_STRING("password1", u.cfg.consolePass());
  TEST_ASSERT_TRUE(u.cfg.feature(Feature::Pressure) == FeatureMode::Observe);
  TEST_ASSERT_TRUE(u.cfg.alertNotify(AlertId::LampAge) == AlertNotify::LogOnly);
  TEST_ASSERT_TRUE(nvs.data["modes"] == modes);
  u.run(5);
  TEST_ASSERT_TRUE(u.ctl.outputs().valve_relay);  // and nothing moved
  TEST_ASSERT_TRUE(u.ctl.outputs().uv_power);

  Unit after(nvs);  // the lamp record was saved at once
  TEST_ASSERT_LESS_THAN(6, after.ctl.snapshot(after.now()).lamp.hours_s);
}

void test_data_reset_never_clears_a_latch() {
  for (AlertId id : kSafety) {
    FakeNvs nvs;
    {
      storage::LatchStore st(nvs);
      st.load();
      TEST_ASSERT_TRUE(st.set(id, kT0 - 50));
    }
    Unit u(nvs);
    u.run(5);
    const auto record = nvs.data["latch"];
    TEST_ASSERT_TRUE(u.ctl.interlock().latched(id));
    u.ctl.benchDataReset(u.now());
    u.run(5);
    TEST_ASSERT_TRUE(u.ctl.interlock().latched(id));
    TEST_ASSERT_TRUE(u.reg.listed(id));
    TEST_ASSERT_TRUE(nvs.data["latch"] == record);
    TEST_ASSERT_FALSE(u.ctl.outputs().valve_relay);
    Unit again(nvs);  // and it holds across a reboot
    TEST_ASSERT_TRUE(again.ctl.interlock().latched(id));
  }
}

// --- cmd/config ---------------------------------------------------------------------------

void test_config_command_is_all_or_nothing() {
  FakeNvs nvs;
  Unit    u(nvs);
  const uint32_t       rev    = u.cfg.revision();
  const config::Change range[] = {{Key::ValveDwellS, 45}, {Key::UvMinOnS, 99999}};
  auto                 r       = u.ctl.configCommand(range, 2);
  TEST_ASSERT_TRUE(r.result == interlock::Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("out_of_range: uv_min_on_s", r.reason);
  TEST_ASSERT_EQUAL(30, u.cfg.u32(Key::ValveDwellS));

  // A cross-key rule, against a value that isn't in the message; the reason names the key sent.
  const config::Change cross[] = {{Key::ValveDwellS, 45}, {Key::LampWarnD, 400}};
  r                            = u.ctl.configCommand(cross, 2);
  TEST_ASSERT_TRUE(r.result == interlock::Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("out_of_range: lamp_warn_d", r.reason);
  TEST_ASSERT_EQUAL(30, u.cfg.u32(Key::ValveDwellS));
  TEST_ASSERT_EQUAL(rev, u.cfg.revision());

  const config::Change good[] = {{Key::LampWarnD, 400}, {Key::LampAlarmD, 430}};
  r                           = u.ctl.configCommand(good, 2);
  TEST_ASSERT_TRUE(r.result == interlock::Result::Accepted);
  TEST_ASSERT_EQUAL(400, u.cfg.u32(Key::LampWarnD));
  TEST_ASSERT_EQUAL(430, u.cfg.u32(Key::LampAlarmD));
  TEST_ASSERT_EQUAL(rev + 1, u.cfg.revision());

  r = u.ctl.configCommand(good, 2);  // already in force: no flash write
  TEST_ASSERT_TRUE(r.result == interlock::Result::Ignored);
  TEST_ASSERT_EQUAL(rev + 1, u.cfg.revision());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_default_is_off);
  RUN_TEST(test_settings_round_trip);
  RUN_TEST(test_missing_or_bad_saved_feature_is_off);
  RUN_TEST(test_saved_log_only_for_a_safety_alert_is_refused);
  RUN_TEST(test_the_largest_config_fits_its_record);
  RUN_TEST(test_each_alert_at_each_setting);
  RUN_TEST(test_observe_mutes_even_an_alert_set_to_notify);
  RUN_TEST(test_alerts_of_several_features);
  RUN_TEST(test_log_only_setting_per_alert);
  RUN_TEST(test_a_safety_alert_cant_be_muted_or_dropped);
  RUN_TEST(test_only_mains_on_moves_a_relay);
  RUN_TEST(test_data_reset_clears_bench_data_only);
  RUN_TEST(test_data_reset_never_clears_a_latch);
  RUN_TEST(test_config_command_is_all_or_nothing);
  return UNITY_END();
}

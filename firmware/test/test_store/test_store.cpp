// SPDX-License-Identifier: MIT
//
// FW-02: config persistence, migration and reset-with-warning, throttled commits, and the
// latch round-trip (FR-C1, FR-C2, FR-UV7), against a fake NVS backend.

#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using config::Config;
using config::ControlMode;
using config::Key;
using storage::LatchLoad;
using storage::LoadStatus;

namespace {

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  int                                         writes     = 0;
  bool                                        fail_write = false;
  bool                                        fail_read  = false;

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    if (fail_read) {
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
    ++writes;
    if (fail_write) return false;
    data[key].assign(d, d + len);
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

std::vector<uint8_t> encode(const Config& c) {
  std::vector<uint8_t> out(storage::kMaxConfigBlob);
  size_t               n = storage::encode_config(c, out.data(), out.size());
  TEST_ASSERT_TRUE(n > 0);
  out.resize(n);
  return out;
}

// Rewrites header CRC after a test edits the payload.
void fix_crc(std::vector<uint8_t>& b) {
  uint32_t crc = storage::crc32(b.data() + 12, b.size() - 12);
  for (int i = 0; i < 4; ++i) b[8 + i] = static_cast<uint8_t>(crc >> (8 * i));
}

// Finds a record by ID in an encoded blob; returns its data offset or 0.
size_t find_record(const std::vector<uint8_t>& b, uint8_t id) {
  for (size_t pos = 12; pos + 2 <= b.size(); pos += 2 + b[pos + 1]) {
    if (b[pos] == id) return pos + 2;
  }
  return 0;
}

void set_schema(std::vector<uint8_t>& b, uint16_t schema) {
  b[4] = static_cast<uint8_t>(schema);
  b[5] = static_cast<uint8_t>(schema >> 8);
}

void put_double(std::vector<uint8_t>& b, size_t at, double d) {
  uint64_t u;
  std::memcpy(&u, &d, 8);
  for (int i = 0; i < 8; ++i) b[at + i] = static_cast<uint8_t>(u >> (8 * i));
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- defaults and round-trip -------------------------------------------------------------

void test_first_boot_gives_defaults_without_warning() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  storage::LoadReport  r = store.load(0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::FirstBoot);
  TEST_ASSERT_FALSE(r.warn);
  TEST_ASSERT_FALSE(store.dirty());
  TEST_ASSERT_EQUAL_UINT32(300, c.u32(Key::UvWarmupTimeoutS));
  store.service(600000);
  TEST_ASSERT_EQUAL(0, nvs.writes);  // defaults aren't written until something changes
}

void test_round_trip_all_settings() {
  Config a;
  a.set(Key::ValveDwellS, 120);
  a.set(Key::PDeadbandPsi, 0.25);
  a.set(Key::PumpOffA, 3.5);
  a.set(Key::PumpOnA, 6.0);
  a.set(Key::Buzzer, 1);
  a.set(Key::DiagRaw, 1);  // not persisted
  a.setControlMode(ControlMode::Auto);
  a.setUvReset(config::UvReset::Off);
  a.setValveReset(config::ValveReset::Hold);
  a.setSpareEnabled(config::Spare::Relay4, true);
  a.setSpareEnabled(config::Spare::Input6, true);
  a.setDeviceId("well-2");
  a.setDropletPrefix("droplet-12CD");
  a.setCtGain(0.5f);
  config::ChannelCal cal{};
  cal.n      = 2;
  cal.pts[0] = {0.5f, 0.0f};
  cal.pts[1] = {4.5f, 100.0f};
  a.setCalibration(1, cal);

  std::vector<uint8_t> blob = encode(a);
  Config               b;
  storage::LoadReport  r =
      storage::decode_config(blob.data(), blob.size(), b, storage::kMigrations,
                             storage::kMigrationCount);
  TEST_ASSERT_TRUE(b.uvReset() == config::UvReset::Off);
  TEST_ASSERT_TRUE(b.valveReset() == config::ValveReset::Hold);
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    TEST_ASSERT_EQUAL(i == 2 || i == 3, b.spareEnabled(static_cast<config::Spare>(i)));
  }
  TEST_ASSERT_TRUE(r.status == LoadStatus::Loaded);
  TEST_ASSERT_FALSE(r.warn);
  TEST_ASSERT_EQUAL_UINT16(config::kSchema, r.stored_schema);
  for (size_t i = 0; i < config::kKeyCount; ++i) {
    Key k = static_cast<Key>(i);
    if (k == Key::DiagRaw) continue;
    if (!a.isSet(k)) {
      TEST_ASSERT_FALSE_MESSAGE(b.isSet(k), config::info(k).name);
    } else {
      TEST_ASSERT_TRUE_MESSAGE(a.get(k) == b.get(k), config::info(k).name);
    }
  }
  TEST_ASSERT_FALSE(b.flag(Key::DiagRaw));
  TEST_ASSERT_TRUE(b.controlMode() == ControlMode::Auto);
  TEST_ASSERT_EQUAL_STRING("well-2", b.deviceId());
  TEST_ASSERT_EQUAL_STRING("droplet-12CD", b.dropletPrefix());
  TEST_ASSERT_EQUAL_FLOAT(0.5f, b.ctGain());
  TEST_ASSERT_EQUAL_UINT8(2, b.calibration(1).n);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, b.calibration(1).pts[1].psi);
  TEST_ASSERT_EQUAL_UINT8(0, b.calibration(0).n);
}

// Record 108. One from before FW-13 has none: the default, and no warning.
void test_droplet_prefix_record() {
  const auto load = [](std::vector<uint8_t>& b, Config& c) {
    b[6] = static_cast<uint8_t>((b.size() - 12) & 0xFF);
    b[7] = static_cast<uint8_t>((b.size() - 12) >> 8);
    fix_crc(b);
    return storage::decode_config(b.data(), b.size(), c, storage::kMigrations,
                                  storage::kMigrationCount);
  };
  Config a;
  a.setDropletPrefix("droplet-12CD");
  const std::vector<uint8_t> blob = encode(a);
  const size_t               at   = find_record(blob, 108);
  TEST_ASSERT_TRUE(at > 0);
  Config c;
  auto   absent = blob;
  absent.erase(absent.begin() + at - 2, absent.begin() + at + 12);
  TEST_ASSERT_EQUAL(0, find_record(absent, 108));
  storage::LoadReport r = load(absent, c);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Loaded);
  TEST_ASSERT_FALSE(r.warn);
  TEST_ASSERT_EQUAL_STRING("droplet-49B0", c.dropletPrefix());
  for (uint8_t ch : {uint8_t{'/'}, uint8_t{'#'}, uint8_t{0}}) {  // unusable: the default, and it says so
    auto bad    = blob;
    bad[at + 7] = ch;
    r           = load(bad, c);
    TEST_ASSERT_EQUAL(1, r.defaulted);
    TEST_ASSERT_TRUE(r.warn);
    TEST_ASSERT_EQUAL_STRING("droplet-49B0", c.dropletPrefix());
  }
  auto longer = blob;
  longer[at - 1] = config::kDropletPrefixMax + 1;
  longer.insert(longer.begin() + at, config::kDropletPrefixMax + 1 - 12, 'x');
  r = load(longer, c);
  TEST_ASSERT_EQUAL(1, r.defaulted);
  TEST_ASSERT_EQUAL_STRING("droplet-49B0", c.dropletPrefix());
}

// Record 109 (FW-14). Absent or unusable: the default. An image that doesn't know a record reads the rest.
void test_ct_gain_record() {
  const auto load = [](std::vector<uint8_t>& b, Config& c) {
    b[6] = static_cast<uint8_t>((b.size() - 12) & 0xFF);
    b[7] = static_cast<uint8_t>((b.size() - 12) >> 8);
    fix_crc(b);
    return storage::decode_config(b.data(), b.size(), c, storage::kMigrations,
                                  storage::kMigrationCount);
  };
  Config a;
  a.setCtGain(0.5f);
  a.setFeature(config::Feature::Pump, config::FeatureMode::On);  // comes after it
  const std::vector<uint8_t> blob = encode(a);
  const size_t               at   = find_record(blob, 109);
  TEST_ASSERT_TRUE(at > 0);
  Config c;
  auto   absent = blob;
  absent.erase(absent.begin() + at - 2, absent.begin() + at + 4);
  TEST_ASSERT_FALSE(load(absent, c).warn);
  TEST_ASSERT_EQUAL_FLOAT(0.473f, c.ctGain());
  for (float v : {NAN, 0.0f, 0.29f, 0.71f, INFINITY}) {
    auto bad = blob;
    std::memcpy(&bad[at], &v, 4);
    const storage::LoadReport r = load(bad, c);
    TEST_ASSERT_EQUAL(1, r.defaulted);
    TEST_ASSERT_EQUAL_FLOAT(0.473f, c.ctGain());
    TEST_ASSERT_TRUE(c.feature(config::Feature::Pump) == config::FeatureMode::On);
  }
  // As an older image sees it: a record with an ID that nothing uses.
  auto unknown    = blob;
  unknown[at - 2] = 200;
  TEST_ASSERT_FALSE(load(unknown, c).warn);
  TEST_ASSERT_EQUAL_FLOAT(0.473f, c.ctGain());
  TEST_ASSERT_TRUE(c.feature(config::Feature::Pump) == config::FeatureMode::On);
}

// Every setting at its longest still fits the record: one that didn't would never be saved.
void test_largest_config_fits() {
  Config a;
  a.set(Key::PumpOnA, 6);
  a.set(Key::PumpOffA, 3);
  a.set(Key::DecayRatePsiMin, 1);
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    a.setAlertNotify(static_cast<alerts::AlertId>(i), config::AlertNotify::LogOnly);
  }
  TEST_ASSERT_TRUE(a.setDeviceId(std::string(config::kDeviceIdMax, 'x').c_str()));
  TEST_ASSERT_TRUE(a.setDropletPrefix(std::string(config::kDropletPrefixMax, 'x').c_str()));
  TEST_ASSERT_TRUE(a.setConsolePass(std::string(config::kConsolePassMax, 'x').c_str()));
  config::NetSettings n{};
  std::memset(n.wifi_ssid, 'x', config::kSsidMax);
  std::memset(n.wifi_pass, 'x', config::kSecretMax);
  std::memset(n.mqtt_host, 'x', config::kHostMax);
  std::memset(n.mqtt_user, 'x', config::kUserMax);
  std::memset(n.mqtt_pass, 'x', config::kSecretMax);
  n.mqtt_port = 1883;
  TEST_ASSERT_TRUE(a.setNet(n));
  config::ChannelCal cal{};
  for (; cal.n < config::kCalMaxPoints; ++cal.n) {
    cal.pts[cal.n] = {static_cast<float>(cal.n), static_cast<float>(cal.n)};
  }
  for (size_t ch = 0; ch < config::kCalChannels; ++ch) TEST_ASSERT_TRUE(a.setCalibration(ch, cal));
  for (size_t i = 0; i < config::kProbeCals; ++i) {
    TEST_ASSERT_TRUE(a.setProbeCal(i, {999.0f, 10010.0f, 0.5f}));
  }
  a.set(Key::UvChamberHighF, 110);
  for (size_t i = 0; i < config::kKeyCount; ++i) {
    TEST_ASSERT_TRUE_MESSAGE(a.isSet(static_cast<Key>(i)), config::info(static_cast<Key>(i)).name);
  }
  const size_t size = encode(a).size();
  char         msg[48];
  std::snprintf(msg, sizeof msg, "largest config %u bytes", static_cast<unsigned>(size));
  TEST_MESSAGE(msg);
}

// --- reset with warning ------------------------------------------------------------------

void test_corrupt_record_resets_with_warning_and_rewrites() {
  FakeNvs nvs;
  Config  a;
  a.set(Key::ValveDwellS, 120);
  nvs.data["cfg"] = encode(a);
  nvs.data["cfg"].back() ^= 0x55;  // flip a payload byte

  Config               c;
  storage::ConfigStore store(nvs, c);
  storage::LoadReport  r = store.load(0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Reset);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_NOT_NULL(std::strstr(r.reason, "CRC"));
  TEST_ASSERT_EQUAL_UINT32(30, c.u32(Key::ValveDwellS));
  TEST_ASSERT_TRUE(store.dirty());
  store.service(10000);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  Config check;
  TEST_ASSERT_TRUE(storage::decode_config(nvs.data["cfg"].data(), nvs.data["cfg"].size(), check,
                                          nullptr, 0)
                       .status == LoadStatus::Loaded);
}

void test_garbage_and_truncated_records_reset() {
  Config  c;
  uint8_t junk[20] = {1, 2, 3};
  TEST_ASSERT_TRUE(storage::decode_config(junk, sizeof junk, c, nullptr, 0).status ==
                   LoadStatus::Reset);
  std::vector<uint8_t> blob = encode(Config{});
  blob.pop_back();
  TEST_ASSERT_TRUE(storage::decode_config(blob.data(), blob.size(), c, nullptr, 0).status ==
                   LoadStatus::Reset);
}

void test_newer_schema_resets_with_warning() {
  // A downgrade: the record is from firmware newer than this.
  std::vector<uint8_t> blob = encode(Config{});
  set_schema(blob, config::kSchema + 1);
  Config              c;
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Reset);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_EQUAL_UINT16(config::kSchema + 1, r.stored_schema);
}

void test_out_of_range_value_takes_default_with_warning() {
  Config a;
  a.set(Key::ValveDwellS, 120);
  a.set(Key::UvMinOnS, 1200);
  std::vector<uint8_t> blob = encode(a);
  size_t               at   = find_record(blob, config::info(Key::ValveDwellS).store_id);
  TEST_ASSERT_TRUE(at > 0);
  put_double(blob, at, 5);  // below the 10 s floor
  fix_crc(blob);

  Config              c;
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Loaded);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_EQUAL(1, r.defaulted);
  TEST_ASSERT_EQUAL_UINT32(30, c.u32(Key::ValveDwellS));  // default
  TEST_ASSERT_EQUAL_UINT32(1200, c.u32(Key::UvMinOnS));   // the rest survive
}

void test_broken_cross_rule_resets_the_pair() {
  Config a;
  a.set(Key::LampAlarmD, 400);
  std::vector<uint8_t> blob = encode(a);
  put_double(blob, find_record(blob, config::info(Key::LampWarnD).store_id), 500);
  fix_crc(blob);
  Config              c;
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_EQUAL_UINT32(335, c.u32(Key::LampWarnD));
  TEST_ASSERT_EQUAL_UINT32(365, c.u32(Key::LampAlarmD));
}

void test_bad_local_settings_take_defaults() {
  Config a;
  a.setControlMode(ControlMode::Auto);
  std::vector<uint8_t> blob = encode(a);
  blob[find_record(blob, 100)] = 7;  // no such control mode
  blob[find_record(blob, 104)] = 2;
  blob[find_record(blob, 105)] = 3;
  blob[find_record(blob, 107)] = 0x7F;  // a bit no spare has: none is trusted
  fix_crc(blob);
  Config              c;
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_TRUE(c.controlMode() == ControlMode::Manual);  // the safe default
  TEST_ASSERT_TRUE(c.uvReset() == config::UvReset::Off);
  TEST_ASSERT_TRUE(c.valveReset() == config::ValveReset::Close);
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    TEST_ASSERT_FALSE(c.spareEnabled(static_cast<config::Spare>(i)));
  }
}

// --- migration ---------------------------------------------------------------------------

void step_1_to_2(storage::RawTunables& raw) {
  // Example: schema 2 stores valve_dwell_s (ID 7) in tenths of a minute. Doubling stands in.
  if (raw.present[7]) raw.value[7] = raw.value[7] * 2;
  raw.present[60] = true;  // a key schema 2 dropped; nothing reads ID 60
  raw.value[60]   = 1;
}

void test_migration_runs_steps_in_order() {
  Config a;
  a.set(Key::ValveDwellS, 40);
  a.set(Key::UvMinOnS, 1200);
  std::vector<uint8_t>     blob    = encode(a);  // schema 1
  const storage::Migration steps[] = {{1, step_1_to_2}};
  Config                   c;
  storage::LoadReport      r = storage::decode_config(blob.data(), blob.size(), c, steps, 1, 2);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Migrated);
  TEST_ASSERT_FALSE(r.warn);
  TEST_ASSERT_EQUAL_UINT16(1, r.stored_schema);
  TEST_ASSERT_EQUAL_UINT32(80, c.u32(Key::ValveDwellS));
  TEST_ASSERT_EQUAL_UINT32(1200, c.u32(Key::UvMinOnS));
}

void test_missing_migration_step_resets() {
  std::vector<uint8_t> blob = encode(Config{});
  Config               c;
  c.set(Key::ValveDwellS, 99);
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0, 3);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Reset);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_EQUAL_UINT32(30, c.u32(Key::ValveDwellS));
}

void test_missing_key_takes_default() {
  // A record from before a key existed: drop the buzzer record.
  Config a;
  a.set(Key::Buzzer, 1);
  a.set(Key::ValveDwellS, 50);
  std::vector<uint8_t> blob = encode(a);
  size_t               at   = find_record(blob, config::info(Key::Buzzer).store_id) - 2;
  blob.erase(blob.begin() + at, blob.begin() + at + 10);
  uint16_t payload = static_cast<uint16_t>(blob.size() - 12);
  blob[6]          = static_cast<uint8_t>(payload);
  blob[7]          = static_cast<uint8_t>(payload >> 8);
  fix_crc(blob);
  Config              c;
  storage::LoadReport r = storage::decode_config(blob.data(), blob.size(), c, nullptr, 0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Loaded);
  TEST_ASSERT_FALSE(r.warn);
  TEST_ASSERT_FALSE(c.flag(Key::Buzzer));
  TEST_ASSERT_EQUAL_UINT32(50, c.u32(Key::ValveDwellS));
}

// --- throttled commits -------------------------------------------------------------------

void test_commit_waits_for_changes_to_settle() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  store.load(0);
  c.set(Key::ValveDwellS, 40);
  store.service(1000);
  TEST_ASSERT_EQUAL(0, nvs.writes);
  c.set(Key::ValveDwellS, 50);
  store.service(4000);
  store.service(8000);  // 4 s after the last change: not settled
  TEST_ASSERT_EQUAL(0, nvs.writes);
  store.service(9000);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  TEST_ASSERT_FALSE(store.dirty());
  Config check;
  storage::decode_config(nvs.data["cfg"].data(), nvs.data["cfg"].size(), check, nullptr, 0);
  TEST_ASSERT_EQUAL_UINT32(50, check.u32(Key::ValveDwellS));
}

void test_commits_at_most_once_a_minute() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  store.load(0);
  c.set(Key::ValveDwellS, 40);
  store.service(0);
  store.service(10000);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  c.set(Key::ValveDwellS, 41);
  store.service(11000);
  store.service(30000);
  store.service(69999);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  store.service(70000);
  TEST_ASSERT_EQUAL(2, nvs.writes);
}

void test_steady_changes_still_commit_by_max_delay() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  store.load(0);
  uint32_t t = 0;
  for (int i = 0; i < 400 && nvs.writes == 0; ++i, t += 1000) {
    c.set(Key::ValveDwellS, 10 + (i % 2));  // never settles
    store.service(t);
  }
  TEST_ASSERT_EQUAL(1, nvs.writes);
  TEST_ASSERT_EQUAL_UINT32(storage::ConfigStore::kMaxDelayMs, t - 1000);
}

void test_flush_commits_now_and_noop_when_clean() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  store.load(0);
  TEST_ASSERT_TRUE(store.flush(1));
  TEST_ASSERT_EQUAL(0, nvs.writes);
  c.setDeviceId("well3");
  TEST_ASSERT_TRUE(store.flush(2));
  TEST_ASSERT_EQUAL(1, nvs.writes);
}

void test_failed_commit_stays_dirty_and_retries() {
  FakeNvs              nvs;
  Config               c;
  storage::ConfigStore store(nvs, c);
  store.load(0);
  nvs.fail_write = true;
  c.set(Key::ValveDwellS, 40);
  store.service(0);
  store.service(6000);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  TEST_ASSERT_EQUAL_UINT32(1, store.failures());
  TEST_ASSERT_TRUE(store.dirty());
  nvs.fail_write = false;
  store.service(30000);  // within the interval: no hammering
  TEST_ASSERT_EQUAL(1, nvs.writes);
  store.service(66000);
  TEST_ASSERT_EQUAL(2, nvs.writes);
  TEST_ASSERT_FALSE(store.dirty());
}

void test_reload_after_commit() {
  FakeNvs nvs;
  {
    Config               c;
    storage::ConfigStore store(nvs, c);
    store.load(0);
    c.set(Key::UvWarmupTimeoutS, 420);
    c.setControlMode(ControlMode::Auto);
    store.flush(1);
  }
  Config               c;
  storage::ConfigStore store(nvs, c);
  storage::LoadReport  r = store.load(0);
  TEST_ASSERT_TRUE(r.status == LoadStatus::Loaded);
  TEST_ASSERT_FALSE(store.dirty());
  TEST_ASSERT_EQUAL_UINT32(420, c.u32(Key::UvWarmupTimeoutS));
  TEST_ASSERT_TRUE(c.controlMode() == ControlMode::Auto);
}

// --- latches (FR-UV7) --------------------------------------------------------------------

void test_net_settings_round_trip_and_validation() {
  Config c;
  TEST_ASSERT_FALSE(config::net_configured(c.net()));
  TEST_ASSERT_EQUAL_UINT16(1883, c.net().mqtt_port);
  TEST_ASSERT_EQUAL_STRING("aqualink", c.net().mqtt_user);

  config::NetSettings n = c.net();
  std::strcpy(n.wifi_ssid, "home-net");
  std::strcpy(n.wifi_pass, "pa$$w0rd!");
  std::strcpy(n.mqtt_host, "192.0.2.10");
  std::strcpy(n.mqtt_pass, "secret");
  n.mqtt_port = 1884;
  TEST_ASSERT_TRUE(c.setNet(n));
  TEST_ASSERT_TRUE(config::net_configured(c.net()));

  // Longest values still fit the record.
  std::memset(n.wifi_ssid, 'S', config::kSsidMax);
  n.wifi_ssid[config::kSsidMax] = '\0';
  std::memset(n.wifi_pass, 'p', config::kSecretMax);
  n.wifi_pass[config::kSecretMax] = '\0';
  std::memset(n.mqtt_host, 'h', config::kHostMax);
  n.mqtt_host[config::kHostMax] = '\0';
  std::memset(n.mqtt_user, 'u', config::kUserMax);
  n.mqtt_user[config::kUserMax] = '\0';
  std::memset(n.mqtt_pass, 'q', config::kSecretMax);
  n.mqtt_pass[config::kSecretMax] = '\0';
  TEST_ASSERT_TRUE(c.setNet(n));

  Config d;
  auto   blob = encode(c);
  auto   rep  = storage::decode_config(blob.data(), blob.size(), d, nullptr, 0);
  TEST_ASSERT_EQUAL(0, rep.defaulted);
  TEST_ASSERT_EQUAL_MEMORY(&c.net(), &d.net(), sizeof(config::NetSettings));

  // Rejected: a space, a control character, port 0.
  config::NetSettings bad = c.net();
  std::strcpy(bad.wifi_ssid, "two words");
  TEST_ASSERT_FALSE(c.setNet(bad));
  bad = c.net();
  bad.mqtt_pass[0] = '\t';
  TEST_ASSERT_FALSE(c.setNet(bad));
  bad = c.net();
  bad.mqtt_port = 0;
  TEST_ASSERT_FALSE(c.setNet(bad));
}

// FW-19: the console password is a local setting in its own record.
void test_console_pass_round_trip_and_validation() {
  Config c;
  TEST_ASSERT_EQUAL_STRING("", c.consolePass());  // unset: network console shut
  TEST_ASSERT_FALSE(c.setConsolePass("short"));
  TEST_ASSERT_FALSE(c.setConsolePass("has a space"));
  TEST_ASSERT_TRUE(c.setConsolePass("correct-horse-9"));
  const uint32_t rev = c.revision();
  TEST_ASSERT_TRUE(c.setConsolePass("correct-horse-9"));
  TEST_ASSERT_EQUAL_UINT32(rev, c.revision());  // unchanged: no commit

  Config d;
  auto   blob = encode(c);
  auto   rep  = storage::decode_config(blob.data(), blob.size(), d, nullptr, 0);
  TEST_ASSERT_EQUAL(0, rep.defaulted);
  TEST_ASSERT_EQUAL_STRING("correct-horse-9", d.consolePass());

  // The longest password with the longest other values still fits the blob.
  char longest[config::kConsolePassMax + 1];
  std::memset(longest, 'x', config::kConsolePassMax);
  longest[config::kConsolePassMax] = '\0';
  TEST_ASSERT_TRUE(c.setConsolePass(longest));
  TEST_ASSERT_FALSE(encode(c).empty());
  TEST_ASSERT_TRUE(c.setConsolePass(""));  // back to unset
}

void test_latch_round_trip_across_reboot() {
  FakeNvs nvs;
  {
    storage::LatchStore l(nvs);
    TEST_ASSERT_TRUE(l.load() == LatchLoad::Empty);
    TEST_ASSERT_FALSE(l.any());
    TEST_ASSERT_TRUE(l.set(alerts::AlertId::UvFault, 1765000000));
    TEST_ASSERT_TRUE(l.set(alerts::AlertId::ValveBranchFault, 0));  // wall unknown
    TEST_ASSERT_EQUAL(2, nvs.writes);  // written through, not throttled
  }
  storage::LatchStore l(nvs);
  TEST_ASSERT_TRUE(l.load() == LatchLoad::Loaded);
  TEST_ASSERT_TRUE(l.isSet(alerts::AlertId::UvFault));
  TEST_ASSERT_EQUAL_INT64(1765000000, l.raisedUnix(alerts::AlertId::UvFault));
  TEST_ASSERT_TRUE(l.isSet(alerts::AlertId::ValveBranchFault));
  TEST_ASSERT_FALSE(l.isSet(alerts::AlertId::UvSenseFault));
  TEST_ASSERT_FALSE(l.isSet(alerts::AlertId::ValveCircuitFault));
}

void test_latch_keeps_first_raised_time_and_clear_persists() {
  FakeNvs             nvs;
  storage::LatchStore l(nvs);
  l.load();
  l.set(alerts::AlertId::UvSenseFault, 1765000000);
  l.set(alerts::AlertId::UvSenseFault, 1765009999);
  TEST_ASSERT_EQUAL(1, nvs.writes);
  TEST_ASSERT_EQUAL_INT64(1765000000, l.raisedUnix(alerts::AlertId::UvSenseFault));
  TEST_ASSERT_TRUE(l.clear(alerts::AlertId::UvSenseFault));
  storage::LatchStore after(nvs);
  TEST_ASSERT_TRUE(after.load() == LatchLoad::Loaded);
  TEST_ASSERT_FALSE(after.any());
}

void test_latch_rejects_info_alerts() {
  FakeNvs             nvs;
  storage::LatchStore l(nvs);
  l.load();
  TEST_ASSERT_FALSE(l.set(alerts::AlertId::LampAge, 1));
  TEST_ASSERT_FALSE(l.isSet(alerts::AlertId::LampAge));
  TEST_ASSERT_EQUAL(0, nvs.writes);
}

// FW-27 added a slot. The record from before it keeps its latches, each with its time.
void test_latch_record_from_before_interlock_fault_loads() {
  for (unsigned mask = 0; mask < 16; ++mask) {
    std::vector<uint8_t> b = {'A', 'Q', 'L', 'T', 1, static_cast<uint8_t>(mask)};
    for (int i = 0; i < 4; ++i) {
      const uint64_t ts = 1765000000u + static_cast<unsigned>(i);
      for (int k = 0; k < 8; ++k) b.push_back(static_cast<uint8_t>(ts >> (8 * k)));
    }
    const uint32_t crc = storage::crc32(b.data(), b.size());
    for (int k = 0; k < 4; ++k) b.push_back(static_cast<uint8_t>(crc >> (8 * k)));
    FakeNvs nvs;
    nvs.data["latch"] = b;
    storage::LatchStore l(nvs);
    TEST_ASSERT_TRUE(l.load() == LatchLoad::Loaded);
    for (size_t i = 0; i < 4; ++i) {
      const bool set = (mask >> i & 1) != 0;
      TEST_ASSERT_EQUAL(set, l.isSet(storage::kLatchAlerts[i]));
      TEST_ASSERT_EQUAL_INT64(set ? 1765000000 + static_cast<int64_t>(i) : 0,
                              l.raisedUnix(storage::kLatchAlerts[i]));
    }
    TEST_ASSERT_FALSE(l.isSet(alerts::AlertId::InterlockFault));
    TEST_ASSERT_TRUE(l.set(alerts::AlertId::InterlockFault, 9));
    storage::LatchStore again(nvs);
    TEST_ASSERT_TRUE(again.load() == LatchLoad::Loaded);
    TEST_ASSERT_TRUE(again.isSet(alerts::AlertId::InterlockFault));
    TEST_ASSERT_EQUAL((mask & 1) != 0, again.isSet(alerts::AlertId::UvFault));
  }
}

void test_corrupt_latch_record_fails_closed() {
  FakeNvs nvs;
  {
    storage::LatchStore l(nvs);
    l.load();
    l.set(alerts::AlertId::UvFault, 1765000000);
  }
  nvs.data["latch"][6] ^= 0x01;  // CRC now fails
  storage::LatchStore l(nvs);
  TEST_ASSERT_TRUE(l.load() == LatchLoad::Corrupt);
  for (size_t i = 0; i < storage::kLatchCount; ++i) {
    TEST_ASSERT_TRUE(l.isSet(storage::kLatchAlerts[i]));
    TEST_ASSERT_EQUAL_INT64(0, l.raisedUnix(storage::kLatchAlerts[i]));
  }
  nvs.data["latch"].resize(3);  // truncated
  TEST_ASSERT_TRUE(l.load() == LatchLoad::Corrupt);
}

void test_latch_write_failure_still_latches_in_ram() {
  FakeNvs             nvs;
  storage::LatchStore l(nvs);
  l.load();
  nvs.fail_write = true;
  TEST_ASSERT_FALSE(l.set(alerts::AlertId::ValveCircuitFault, 1765000000));
  TEST_ASSERT_TRUE(l.isSet(alerts::AlertId::ValveCircuitFault));
  TEST_ASSERT_EQUAL_UINT32(1, l.writeFailures());
}

// FW-31: a failed write is owed until one succeeds, for a latch and for a clear.
void test_latch_write_is_owed_until_it_succeeds() {
  constexpr alerts::AlertId kA = alerts::AlertId::UvFault, kB = alerts::AlertId::InterlockFault;
  FakeNvs             nvs;
  storage::LatchStore l(nvs);
  l.load();
  TEST_ASSERT_FALSE(l.unsaved());
  TEST_ASSERT_TRUE(l.save());
  TEST_ASSERT_EQUAL(0, nvs.data.count("latch"));  // nothing owed, nothing written

  nvs.fail_write = true;
  TEST_ASSERT_FALSE(l.set(kA, 1765000000));
  TEST_ASSERT_TRUE(l.unsaved() && l.latchUnsaved());
  TEST_ASSERT_FALSE(l.set(kA, 1765000099));  // already set, and still not in flash
  TEST_ASSERT_FALSE(l.save());
  TEST_ASSERT_TRUE(l.unsaved());
  nvs.fail_write = false;
  TEST_ASSERT_TRUE(l.save());
  TEST_ASSERT_FALSE(l.unsaved() || l.latchUnsaved());
  {
    storage::LatchStore again(nvs);
    TEST_ASSERT_TRUE(again.load() == LatchLoad::Loaded);
    TEST_ASSERT_TRUE(again.isSet(kA));
    TEST_ASSERT_EQUAL_INT64(1765000000, again.raisedUnix(kA));  // the first time, not the retry's
  }

  nvs.fail_write = true;
  TEST_ASSERT_FALSE(l.clear(kA));
  TEST_ASSERT_TRUE(l.unsaved());
  TEST_ASSERT_FALSE(l.latchUnsaved());
  TEST_ASSERT_FALSE(l.clear(kA));
  {
    storage::LatchStore again(nvs);
    again.load();
    TEST_ASSERT_TRUE(again.isSet(kA));  // comes back, rather than being lost
  }
  // Another latch's write settles both.
  nvs.fail_write = false;
  TEST_ASSERT_TRUE(l.set(kB, 5));
  TEST_ASSERT_FALSE(l.unsaved());
  storage::LatchStore again(nvs);
  again.load();
  TEST_ASSERT_TRUE(!again.isSet(kA) && again.isSet(kB));
}

// FW-32: a read error isn't "no latch", and what's assumed is owed to flash.
void test_latch_read_error_sets_every_latch_and_is_owed() {
  FakeNvs nvs;
  for (bool stored : {false, true}) {
    nvs.data.clear();
    if (stored) {
      storage::LatchStore l(nvs);
      l.load();
      l.set(alerts::AlertId::UvFault, 1765000000);
    }
    nvs.fail_read = true;
    storage::LatchStore l(nvs);
    TEST_ASSERT_TRUE(l.load() == LatchLoad::Corrupt);
    nvs.fail_read = false;
    for (alerts::AlertId id : storage::kLatchAlerts) TEST_ASSERT_TRUE(l.isSet(id));
    TEST_ASSERT_TRUE(l.unsaved() && l.latchUnsaved());
    TEST_ASSERT_TRUE(l.save());
    storage::LatchStore again(nvs);
    TEST_ASSERT_TRUE(again.load() == LatchLoad::Loaded);
    for (alerts::AlertId id : storage::kLatchAlerts) TEST_ASSERT_TRUE(again.isSet(id));
  }
}

// FW-32: defaults and a warning, and the stored record is left for the next boot.
void test_config_read_error_leaves_the_record_alone() {
  FakeNvs nvs;
  Config  a;
  a.set(Key::LampWarnD, 300);
  nvs.data["cfg"]   = encode(a);
  const auto stored = nvs.data["cfg"];

  nvs.fail_read = true;
  Config               c;
  storage::ConfigStore s(nvs, c);
  const auto           r = s.load(0);
  TEST_ASSERT_TRUE(r.status == storage::LoadStatus::ReadError);
  TEST_ASSERT_TRUE(r.warn);
  TEST_ASSERT_TRUE(c.setConsolePass("seeded-at-boot"));
  s.leaveStored();
  TEST_ASSERT_FALSE(s.dirty());
  s.service(400000);
  TEST_ASSERT_TRUE(s.flush(400000));
  TEST_ASSERT_TRUE(stored == nvs.data["cfg"]);

  nvs.fail_read = false;
  Config               d;
  storage::ConfigStore t(nvs, d);
  TEST_ASSERT_TRUE(t.load(0).status == storage::LoadStatus::Loaded);
  TEST_ASSERT_EQUAL_UINT32(300, d.u32(Key::LampWarnD));
}

void test_crc32_reference_value() {
  const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, storage::crc32(s, sizeof s));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_first_boot_gives_defaults_without_warning);
  RUN_TEST(test_round_trip_all_settings);
  RUN_TEST(test_droplet_prefix_record);
  RUN_TEST(test_ct_gain_record);
  RUN_TEST(test_largest_config_fits);
  RUN_TEST(test_corrupt_record_resets_with_warning_and_rewrites);
  RUN_TEST(test_garbage_and_truncated_records_reset);
  RUN_TEST(test_newer_schema_resets_with_warning);
  RUN_TEST(test_out_of_range_value_takes_default_with_warning);
  RUN_TEST(test_broken_cross_rule_resets_the_pair);
  RUN_TEST(test_bad_local_settings_take_defaults);
  RUN_TEST(test_migration_runs_steps_in_order);
  RUN_TEST(test_missing_migration_step_resets);
  RUN_TEST(test_missing_key_takes_default);
  RUN_TEST(test_commit_waits_for_changes_to_settle);
  RUN_TEST(test_commits_at_most_once_a_minute);
  RUN_TEST(test_steady_changes_still_commit_by_max_delay);
  RUN_TEST(test_flush_commits_now_and_noop_when_clean);
  RUN_TEST(test_failed_commit_stays_dirty_and_retries);
  RUN_TEST(test_reload_after_commit);
  RUN_TEST(test_net_settings_round_trip_and_validation);
  RUN_TEST(test_console_pass_round_trip_and_validation);
  RUN_TEST(test_latch_round_trip_across_reboot);
  RUN_TEST(test_latch_keeps_first_raised_time_and_clear_persists);
  RUN_TEST(test_latch_rejects_info_alerts);
  RUN_TEST(test_latch_record_from_before_interlock_fault_loads);
  RUN_TEST(test_corrupt_latch_record_fails_closed);
  RUN_TEST(test_latch_write_failure_still_latches_in_ram);
  RUN_TEST(test_latch_write_is_owed_until_it_succeeds);
  RUN_TEST(test_latch_read_error_sets_every_latch_and_is_owed);
  RUN_TEST(test_config_read_error_leaves_the_record_alone);
  RUN_TEST(test_crc32_reference_value);
  return UNITY_END();
}

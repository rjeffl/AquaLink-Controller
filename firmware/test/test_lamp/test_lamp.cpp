// SPDX-License-Identifier: MIT
//
// FW-21: UV lamp hours, starts and age (FR-UV5; contract §3.2, §4.4, §5.4), on the host.
// Hours accrue only while powered and ignore wall-clock steps; `lamp_age` rises warning to
// alarm and `lamp_replaced` resolves it; the wall-clock-unknown case; reboot restores the
// counts within the documented loss.

#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/lamp.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using alerts::AlertRecord;
using alerts::AlertRegistry;
using config::Key;
using lamp::Lamp;
using lamp::LoadResult;
using lamp::Status;

namespace {

constexpr int64_t  kT0  = 1800000000;  // 2027-01-15
constexpr uint32_t kDay = 86400;
constexpr uint32_t kH   = 3600;

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  int                                         writes     = 0;
  bool                                        fail_write = false;

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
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

// One boot of the unit: a monotonic clock from 0, and a wall clock that may be unknown.
struct Rig {
  config::Config cfg;
  FakeNvs&       nvs;
  AlertRegistry  reg;
  Lamp           lamp;
  uint32_t       mono    = 0;
  int64_t        wall0   = kT0;  // wall time at mono 0; 0 = unknown
  bool           power   = false;

  explicit Rig(FakeNvs& n, int64_t wall_at_boot = kT0)
      : nvs(n), lamp(cfg, n, reg), wall0(wall_at_boot) {}

  clock::Now now() const { return clock::Now{mono, wall0 == 0 ? 0 : wall0 + mono}; }
  LoadResult begin() { return lamp.begin(now()); }
  // Ticks once a second for `s` seconds.
  void run(uint32_t s) {
    for (uint32_t i = 0; i < s; ++i) {
      ++mono;
      lamp.tick(power, now());
    }
  }
  // Ticks once per `step` seconds, for long spans.
  void runCoarse(uint32_t s, uint32_t step = 60) {
    for (uint32_t i = 0; i < s; i += step) {
      mono += step;
      lamp.tick(power, now());
    }
  }
  lamp::View view() const { return lamp.view(now()); }
  bool       listed() const { return reg.listed(AlertId::LampAge); }
  AlertRecord record() const {
    AlertRecord recs[alerts::kAlertCount];
    size_t      n = reg.snapshot(recs, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (recs[i].id == AlertId::LampAge) return recs[i];
    }
    TEST_FAIL_MESSAGE("lamp_age not listed");
    return AlertRecord{};
  }
};

// A lamp replaced `days_ago` days before kT0, with its record written.
void seed_replaced(FakeNvs& nvs, uint32_t days_ago) {
  Rig r(nvs);
  r.begin();
  TEST_ASSERT_TRUE(r.lamp.enterReplaced(kT0 - static_cast<int64_t>(days_ago) * kDay, 0, r.now()));
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- first boot -------------------------------------------------------------------------

void test_first_boot_counts_from_now_and_writes_record() {
  FakeNvs nvs;
  Rig     r(nvs);
  TEST_ASSERT_EQUAL(LoadResult::FirstBoot, r.begin());
  TEST_ASSERT_EQUAL(1, nvs.writes);
  auto v = r.view();
  TEST_ASSERT_EQUAL_UINT32(0, v.hours_s);
  TEST_ASSERT_EQUAL_UINT32(0, v.lamp_d);
  TEST_ASSERT_EQUAL_INT64(0, v.replaced_unix_s);  // never replaced: null
  TEST_ASSERT_FALSE(v.replaced);
  TEST_ASSERT_EQUAL(Status::Ok, v.status);
  TEST_ASSERT_FALSE(r.listed());
}

void test_first_boot_days_count_from_cutover() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  r.runCoarse(3 * kDay);
  TEST_ASSERT_EQUAL_UINT32(3, r.view().lamp_d);
  TEST_ASSERT_EQUAL_INT64(0, r.view().replaced_unix_s);
}

void test_corrupt_record_counts_from_now() {
  FakeNvs nvs;
  nvs.data["lamp"] = std::vector<uint8_t>(30, 0xAB);
  Rig r(nvs);
  TEST_ASSERT_EQUAL(LoadResult::Corrupt, r.begin());
  TEST_ASSERT_EQUAL_UINT32(0, r.view().hours_s);
  TEST_ASSERT_EQUAL(1, nvs.writes);  // rewritten at once
}

// --- hours ------------------------------------------------------------------------------

void test_hours_accrue_only_while_powered() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  r.run(600);  // off
  TEST_ASSERT_EQUAL_UINT32(0, r.view().hours_s);
  r.power = true;
  r.run(1800);
  r.power = false;
  r.run(900);
  TEST_ASSERT_EQUAL_UINT32(1800, r.view().hours_s);
  TEST_ASSERT_EQUAL_UINT32(5, r.view().lamp_h_tenths);  // 0.5 h
}

void test_hours_count_the_interval_after_power_on_not_before() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  r.runCoarse(600, 60);  // off, coarse ticks
  r.power = true;
  r.runCoarse(120, 60);  // first coarse tick turns on; only the next interval counts
  TEST_ASSERT_EQUAL_UINT32(60, r.view().hours_s);
}

void test_wall_clock_step_leaves_hours_unchanged() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  r.power = true;
  r.run(1);  // power-on tick
  const uint32_t h0 = r.view().hours_s;
  r.run(kH);
  r.wall0 += 7 * kDay;  // NTP steps forward a week
  r.run(kH);
  r.wall0 -= 30 * kDay;  // and back a month
  r.run(kH);
  TEST_ASSERT_EQUAL_UINT32(h0 + 3 * kH, r.view().hours_s);
  TEST_ASSERT_EQUAL_UINT32(30, r.view().lamp_h_tenths);
}

void test_starts_count_off_to_on_transitions() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  for (int i = 0; i < 3; ++i) {
    r.power = true;
    r.run(10);
    r.power = false;
    r.run(10);
  }
  TEST_ASSERT_EQUAL_UINT32(3, r.view().starts);
}

// --- days and lamp_age ------------------------------------------------------------------

void test_days_follow_the_wall_clock() {
  FakeNvs nvs;
  seed_replaced(nvs, 10);
  Rig r(nvs);
  TEST_ASSERT_EQUAL(LoadResult::Loaded, r.begin());
  TEST_ASSERT_EQUAL_UINT32(10, r.view().lamp_d);
  TEST_ASSERT_EQUAL_INT64(kT0 - 10 * static_cast<int64_t>(kDay), r.view().replaced_unix_s);
  r.wall0 += 5 * kDay;  // wall step moves days (contract: from lamp_replaced_ts)
  r.run(1);
  TEST_ASSERT_EQUAL_UINT32(15, r.view().lamp_d);
}

void test_wall_before_epoch_reads_zero_days() {
  FakeNvs nvs;
  seed_replaced(nvs, 1);
  Rig r(nvs, kT0 - 5 * static_cast<int64_t>(kDay));  // RTC set wrong, before the epoch
  r.begin();
  TEST_ASSERT_EQUAL_UINT32(0, r.view().lamp_d);
  TEST_ASSERT_EQUAL(Status::Ok, r.view().status);
}

void test_warning_then_alarm_at_thresholds() {
  FakeNvs nvs;
  seed_replaced(nvs, 334);
  Rig r(nvs);
  r.begin();
  TEST_ASSERT_EQUAL(Status::Ok, r.view().status);
  TEST_ASSERT_FALSE(r.listed());

  r.runCoarse(kDay);  // day 335 = lamp_warn_d
  TEST_ASSERT_EQUAL(Status::Warning, r.view().status);
  TEST_ASSERT_TRUE(r.listed());
  AlertRecord rec = r.record();
  TEST_ASSERT_EQUAL(alerts::Severity::Warning, rec.severity);
  TEST_ASSERT_TRUE(rec.active);
  TEST_ASSERT_EQUAL_STRING("Lamp 335 d, warning at 335 d", rec.reason);
  const uint32_t seq = r.reg.notifySeq();

  r.runCoarse(29 * kDay, 600);  // day 364: no new notify while the level holds
  TEST_ASSERT_EQUAL(Status::Warning, r.view().status);
  TEST_ASSERT_EQUAL_UINT32(seq, r.reg.notifySeq());
  TEST_ASSERT_EQUAL_UINT16(1, r.record().count);

  r.runCoarse(kDay, 600);  // day 365 = lamp_alarm_d
  TEST_ASSERT_EQUAL(Status::Alarm, r.view().status);
  TEST_ASSERT_EQUAL(alerts::Severity::Alarm, r.record().severity);
  TEST_ASSERT_EQUAL_UINT32(seq + 1, r.reg.notifySeq());
  TEST_ASSERT_EQUAL(alerts::Rollup::Fault, r.reg.rollup());
}

void test_thresholds_follow_config() {
  FakeNvs nvs;
  seed_replaced(nvs, 100);
  Rig r(nvs);
  TEST_ASSERT_EQUAL(config::SetError::Ok, r.cfg.set(Key::LampWarnD, 90));
  r.begin();
  TEST_ASSERT_EQUAL(Status::Warning, r.view().status);
  TEST_ASSERT_EQUAL(config::SetError::Ok, r.cfg.set(Key::LampWarnD, 200));
  r.run(1);
  TEST_ASSERT_EQUAL(Status::Ok, r.view().status);
  TEST_ASSERT_FALSE(r.record().active);  // resolved, still listed until acked
}

void test_past_limit_at_boot_raises_again() {
  FakeNvs nvs;
  seed_replaced(nvs, 400);
  Rig r(nvs);
  r.begin();
  TEST_ASSERT_EQUAL(Status::Alarm, r.view().status);
  TEST_ASSERT_TRUE(r.listed());
  TEST_ASSERT_EQUAL(alerts::Severity::Alarm, r.record().severity);
}

void test_ha_can_ack_lamp_age() {
  FakeNvs nvs;
  seed_replaced(nvs, 340);
  Rig r(nvs);
  r.begin();
  TEST_ASSERT_EQUAL(alerts::AckResult::Ok,
                    r.reg.ack(AlertId::LampAge, alerts::AckSource::Remote, r.now()));
  TEST_ASSERT_TRUE(r.record().acked);
  TEST_ASSERT_TRUE(r.record().active);  // acked, still active: listed (§5.2)
}

// --- lamp_replaced ----------------------------------------------------------------------

void test_replaced_resets_resolves_and_persists_at_once() {
  FakeNvs nvs;
  seed_replaced(nvs, 370);
  Rig r(nvs);
  r.begin();
  r.power = true;
  r.run(kH);
  TEST_ASSERT_EQUAL(Status::Alarm, r.view().status);
  TEST_ASSERT_TRUE(r.view().starts > 0);

  const int writes = nvs.writes;
  TEST_ASSERT_TRUE(r.lamp.replaced(r.now()));
  TEST_ASSERT_EQUAL(writes + 1, nvs.writes);
  TEST_ASSERT_FALSE(r.lamp.dirty());
  auto v = r.view();
  TEST_ASSERT_EQUAL_UINT32(0, v.hours_s);
  TEST_ASSERT_EQUAL_UINT32(0, v.starts);
  TEST_ASSERT_EQUAL_UINT32(0, v.lamp_d);
  TEST_ASSERT_EQUAL_INT64(r.now().unix_s, v.replaced_unix_s);
  TEST_ASSERT_EQUAL(Status::Ok, v.status);
  TEST_ASSERT_FALSE(r.record().active);

  // An HA ack now removes it (acked and inactive, §5.2).
  r.reg.ack(AlertId::LampAge, alerts::AckSource::Remote, r.now());
  TEST_ASSERT_FALSE(r.listed());

  // Hours start again from zero while the lamp stays on.
  r.run(kH);
  TEST_ASSERT_EQUAL_UINT32(kH, r.view().hours_s);

  // A reboot straight after the replacement keeps it.
  Rig r2(nvs);
  r2.begin();
  TEST_ASSERT_TRUE(r2.view().replaced);
  TEST_ASSERT_EQUAL(Status::Ok, r2.view().status);
}

void test_replaced_write_failure_holds_in_ram_and_retries() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  nvs.fail_write = true;
  TEST_ASSERT_FALSE(r.lamp.replaced(r.now()));
  TEST_ASSERT_TRUE(r.view().replaced);
  TEST_ASSERT_EQUAL_UINT32(1, r.lamp.writeFailures());
  nvs.fail_write = false;
  r.run(Lamp::kCommitIntervalS);
  TEST_ASSERT_FALSE(r.lamp.dirty());
  Rig r2(nvs);
  r2.begin();
  TEST_ASSERT_TRUE(r2.view().replaced);
}

// --- wall clock unknown -----------------------------------------------------------------

void test_replaced_with_wall_unknown_reports_null_then_back_dates() {
  FakeNvs nvs;
  Rig     r(nvs, 0);  // RTC lost, no NTP yet
  r.begin();
  r.run(100);
  TEST_ASSERT_TRUE(r.lamp.replaced(r.now()));
  r.run(2 * kDay);
  auto v = r.view();
  TEST_ASSERT_EQUAL_INT64(0, v.replaced_unix_s);  // null: wall unknown at the replacement
  TEST_ASSERT_EQUAL_UINT32(2, v.lamp_d);          // monotonic age carries days

  // NTP arrives: the epoch is back-dated to the moment of the replacement.
  r.wall0 = kT0;
  r.run(1);
  v = r.view();
  TEST_ASSERT_EQUAL_INT64(kT0 + 100, v.replaced_unix_s);
  TEST_ASSERT_EQUAL_UINT32(2, v.lamp_d);
}

void test_replaced_with_wall_unknown_survives_reboot() {
  FakeNvs nvs;
  {
    Rig r(nvs, 0);
    r.begin();
    r.lamp.replaced(r.now());
    r.runCoarse(5 * kDay, 600);
    TEST_ASSERT_TRUE(r.lamp.flush(r.now()));
  }
  Rig r(nvs, 0);  // still no wall clock after the reboot
  r.begin();
  TEST_ASSERT_EQUAL_UINT32(5, r.view().lamp_d);
  TEST_ASSERT_EQUAL_INT64(0, r.view().replaced_unix_s);
  r.wall0 = kT0;
  r.run(1);
  // Back-dated by the age carried across the reboot (5 d before this boot, whose
  // downtime the rig doesn't model).
  TEST_ASSERT_EQUAL_INT64(kT0 - 5 * static_cast<int64_t>(kDay), r.view().replaced_unix_s);
}

void test_wall_lost_after_epoch_keeps_counting_days() {
  FakeNvs nvs;
  seed_replaced(nvs, 10);
  {
    Rig r(nvs);
    r.begin();
    TEST_ASSERT_TRUE(r.lamp.flush(r.now()));
  }
  Rig r(nvs, 0);  // reboot with the RTC lost
  r.begin();
  TEST_ASSERT_EQUAL_UINT32(10, r.view().lamp_d);
  r.runCoarse(3 * kDay, 600);
  TEST_ASSERT_EQUAL_UINT32(13, r.view().lamp_d);
  // Replaced timestamp is still the entered one.
  TEST_ASSERT_EQUAL_INT64(kT0 - 10 * static_cast<int64_t>(kDay), r.view().replaced_unix_s);
}

void test_first_boot_with_wall_unknown_stays_never_replaced() {
  FakeNvs nvs;
  Rig     r(nvs, 0);
  r.begin();
  r.runCoarse(kDay, 600);
  r.wall0 = kT0;
  r.run(1);
  TEST_ASSERT_EQUAL_INT64(0, r.view().replaced_unix_s);  // never replaced: null
  TEST_ASSERT_EQUAL_UINT32(1, r.view().lamp_d);
}

// --- console entry for the installed lamp -----------------------------------------------

void test_enter_replaced_sets_date_and_hours() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  TEST_ASSERT_TRUE(r.lamp.enterReplaced(kT0 - 200 * static_cast<int64_t>(kDay), 4000 * kH, r.now()));
  auto v = r.view();
  TEST_ASSERT_EQUAL_UINT32(200, v.lamp_d);
  TEST_ASSERT_EQUAL_UINT32(40000, v.lamp_h_tenths);
  TEST_ASSERT_TRUE(v.replaced);
  TEST_ASSERT_FALSE(r.lamp.dirty());
}

void test_enter_replaced_rejects_bad_dates() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  TEST_ASSERT_FALSE(r.lamp.enterReplaced(clock::kMinPlausibleUnix - 1, 0, r.now()));
  TEST_ASSERT_FALSE(r.lamp.enterReplaced(kT0 + kDay, 0, r.now()));  // future
  Rig u(nvs, 0);
  u.begin();
  TEST_ASSERT_FALSE(u.lamp.enterReplaced(kT0, 0, u.now()));  // wall unknown
  TEST_ASSERT_FALSE(r.view().replaced);
}

// --- persistence ------------------------------------------------------------------------

void test_commits_on_slow_cadence() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.begin();
  const int w = nvs.writes;
  r.power     = true;
  r.run(1);
  TEST_ASSERT_EQUAL(w + 1, nvs.writes);  // a start is saved at once (FR-A8)
  r.run(Lamp::kCommitIntervalS - 1);
  TEST_ASSERT_EQUAL(w + 1, nvs.writes);
  r.run(1);
  TEST_ASSERT_EQUAL(w + 2, nvs.writes);
  r.runCoarse(24 * kH, 10);
  TEST_ASSERT_EQUAL(w + 26, nvs.writes);  // hourly, not per tick
}

void test_reboot_restores_counts_within_documented_loss() {
  FakeNvs nvs;
  uint32_t hours_before;
  uint32_t starts_before;
  {
    Rig r(nvs);
    r.begin();
    r.power = true;
    r.runCoarse(10 * kH + 1800, 10);  // 10.5 h on, then an unplanned reset
    hours_before  = r.view().hours_s;
    starts_before = r.view().starts;
  }
  Rig r(nvs, kT0 + 10 * kH + 1800 + 30);
  TEST_ASSERT_EQUAL(LoadResult::Loaded, r.begin());
  const uint32_t restored = r.view().hours_s;
  TEST_ASSERT_TRUE(restored <= hours_before);
  TEST_ASSERT_TRUE(hours_before - restored <= Lamp::kCommitIntervalS);
  TEST_ASSERT_EQUAL_UINT32(starts_before, r.view().starts);
}

void test_flush_before_ota_loses_nothing() {
  FakeNvs nvs;
  uint32_t hours_before;
  {
    Rig r(nvs);
    r.begin();
    r.power = true;
    r.run(1234);
    hours_before = r.view().hours_s;
    TEST_ASSERT_TRUE(r.lamp.flush(r.now()));
    TEST_ASSERT_TRUE(r.lamp.flush(r.now()));  // nothing pending: no write needed
  }
  Rig r(nvs);
  r.begin();
  TEST_ASSERT_EQUAL_UINT32(hours_before, r.view().hours_s);
  TEST_ASSERT_EQUAL_UINT32(1, r.view().starts);
}

void test_wire_names() {
  TEST_ASSERT_EQUAL_STRING("ok", lamp::wire(Status::Ok));
  TEST_ASSERT_EQUAL_STRING("warning", lamp::wire(Status::Warning));
  TEST_ASSERT_EQUAL_STRING("alarm", lamp::wire(Status::Alarm));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_first_boot_counts_from_now_and_writes_record);
  RUN_TEST(test_first_boot_days_count_from_cutover);
  RUN_TEST(test_corrupt_record_counts_from_now);
  RUN_TEST(test_hours_accrue_only_while_powered);
  RUN_TEST(test_hours_count_the_interval_after_power_on_not_before);
  RUN_TEST(test_wall_clock_step_leaves_hours_unchanged);
  RUN_TEST(test_starts_count_off_to_on_transitions);
  RUN_TEST(test_days_follow_the_wall_clock);
  RUN_TEST(test_wall_before_epoch_reads_zero_days);
  RUN_TEST(test_warning_then_alarm_at_thresholds);
  RUN_TEST(test_thresholds_follow_config);
  RUN_TEST(test_past_limit_at_boot_raises_again);
  RUN_TEST(test_ha_can_ack_lamp_age);
  RUN_TEST(test_replaced_resets_resolves_and_persists_at_once);
  RUN_TEST(test_replaced_write_failure_holds_in_ram_and_retries);
  RUN_TEST(test_replaced_with_wall_unknown_reports_null_then_back_dates);
  RUN_TEST(test_replaced_with_wall_unknown_survives_reboot);
  RUN_TEST(test_wall_lost_after_epoch_keeps_counting_days);
  RUN_TEST(test_first_boot_with_wall_unknown_stays_never_replaced);
  RUN_TEST(test_enter_replaced_sets_date_and_hours);
  RUN_TEST(test_enter_replaced_rejects_bad_dates);
  RUN_TEST(test_commits_on_slow_cadence);
  RUN_TEST(test_reboot_restores_counts_within_documented_loss);
  RUN_TEST(test_flush_before_ota_loses_nothing);
  RUN_TEST(test_wire_names);
  return UNITY_END();
}

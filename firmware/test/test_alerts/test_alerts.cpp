// SPDX-License-Identifier: MIT
//
// FW-04: alert registry and health roll-up (FR-D6, FR-D7, FR-UI2; contract §5), on the host.

#include <unity.h>

#include <cstring>
#include <string>

#include "logic/alerts.h"

using namespace aqualink::alerts;

namespace {

Now at(uint32_t mono, int64_t unix_s = 0) { return Now{mono, unix_s}; }

std::string reason_of(const AlertRegistry& reg) {
  char buf[160];
  reg.rollupReason(buf, sizeof buf);
  return buf;
}

AlertRecord first(const AlertRegistry& reg) {
  AlertRecord r{};
  TEST_ASSERT_TRUE(reg.snapshot(&r, 1) >= 1);
  return r;
}

AlertRecord find(const AlertRegistry& reg, AlertId id) {
  AlertRecord all[kAlertCount];
  size_t      n = reg.snapshot(all, kAlertCount);
  for (size_t i = 0; i < n; ++i) {
    if (all[i].id == id) return all[i];
  }
  TEST_FAIL_MESSAGE("not listed");
  return AlertRecord{};
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- catalog -----------------------------------------------------------------------------

void test_catalog_matches_contract() {
  TEST_ASSERT_EQUAL_STRING("uv_fault", info(AlertId::UvFault).wire_id);
  TEST_ASSERT_EQUAL_STRING("away_decay", info(AlertId::AwayDecay).wire_id);
  TEST_ASSERT_EQUAL(29, kAlertCount);
  // Stored in the event ring by number: an ID never moves.
  TEST_ASSERT_EQUAL(23, static_cast<int>(AlertId::AwayDecay));
  TEST_ASSERT_EQUAL(24, static_cast<int>(AlertId::ValveCloseUnconfirmed));
  TEST_ASSERT_EQUAL(25, static_cast<int>(AlertId::InterlockFault));
  TEST_ASSERT_EQUAL(26, static_cast<int>(AlertId::SaveFailed));
  TEST_ASSERT_EQUAL(20, static_cast<int>(AlertId::FreezeRisk));
  TEST_ASSERT_EQUAL(27, static_cast<int>(AlertId::UvChamberHot));
  TEST_ASSERT_EQUAL(28, static_cast<int>(AlertId::TempProbe));
  TEST_ASSERT_EQUAL_STRING("freeze_risk", info(AlertId::FreezeRisk).wire_id);
  // The five 1A safety alerts, and nothing else, are safety (contract §5.4).
  for (size_t i = 0; i < kAlertCount; ++i) {
    AlertId id     = static_cast<AlertId>(i);
    bool    safety = i <= static_cast<size_t>(AlertId::ValveBranchFault) ||
                     static_cast<AlertId>(i) == AlertId::InterlockFault;
    TEST_ASSERT_EQUAL_MESSAGE(safety, info(id).cls == AlertClass::Safety, info(id).wire_id);
    if (safety) TEST_ASSERT_TRUE(info(id).default_severity == Severity::Alarm);
    AlertId parsed;
    TEST_ASSERT_TRUE(parse_id(info(id).wire_id, &parsed));
    TEST_ASSERT_TRUE(parsed == id);
  }
  AlertId untouched = AlertId::LampAge;
  TEST_ASSERT_FALSE(parse_id("nope", &untouched));
  TEST_ASSERT_FALSE(parse_id(nullptr, &untouched));
  TEST_ASSERT_TRUE(untouched == AlertId::LampAge);
}

void test_log_only_defaults_are_the_2_to_3_set() {
  AlertRegistry reg;
  const AlertId log_only[] = {AlertId::PumpStartDegraded, AlertId::PumpShortCycle,
                              AlertId::PumpDryRun,        AlertId::PumpOverload,
                              AlertId::UnmeteredDraw,     AlertId::PressureDecay,
                              AlertId::AwayDecay};
  size_t        n        = 0;
  for (size_t i = 0; i < kAlertCount; ++i) n += reg.logOnly(static_cast<AlertId>(i)) ? 1 : 0;
  TEST_ASSERT_EQUAL(sizeof log_only / sizeof log_only[0], n);
  for (AlertId id : log_only) TEST_ASSERT_TRUE(reg.logOnly(id));
}

// --- latching ----------------------------------------------------------------------------

void test_empty_registry_is_ok() {
  AlertRegistry reg;
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Ok);
  TEST_ASSERT_EQUAL_STRING("OK", reason_of(reg).c_str());
  TEST_ASSERT_EQUAL(0, reg.snapshot(nullptr, 0));
  TEST_ASSERT_FALSE(reg.forceAlertPage());
}

void test_raise_records_timestamps_and_reason() {
  AlertRegistry reg;
  reg.raise(AlertId::LowPressure, Severity::Warning, "P1 11.4 psi, below 12.0", at(100, 1700));
  AlertRecord r = first(reg);
  TEST_ASSERT_TRUE(r.id == AlertId::LowPressure);
  TEST_ASSERT_TRUE(r.active);
  TEST_ASSERT_FALSE(r.acked);
  TEST_ASSERT_FALSE(r.log_only);
  TEST_ASSERT_EQUAL_UINT32(100, r.raised_mono_s);
  TEST_ASSERT_EQUAL_INT64(1700, r.raised_unix_s);
  TEST_ASSERT_EQUAL_INT64(1700, r.last_unix_s);
  TEST_ASSERT_EQUAL_UINT16(1, r.count);
  TEST_ASSERT_EQUAL_STRING("P1 11.4 psi, below 12.0", r.reason);
}

void test_reason_is_truncated_to_63_bytes() {
  AlertRegistry reg;
  std::string   long_reason(100, 'x');
  reg.raise(AlertId::ConfigReset, Severity::Warning, long_reason.c_str(), at(1));
  TEST_ASSERT_EQUAL(63, std::strlen(first(reg).reason));
  reg.raise(AlertId::LampAge, Severity::Warning, nullptr, at(2));
  TEST_ASSERT_EQUAL_STRING("", find(reg, AlertId::LampAge).reason);
}

void test_resolve_keeps_record_listed() {
  AlertRegistry reg;
  reg.raise(AlertId::ModbusComm, Severity::Alarm, "no reply", at(10));
  reg.resolve(AlertId::ModbusComm, at(20));
  TEST_ASSERT_TRUE(reg.listed(AlertId::ModbusComm));
  AlertRecord r = first(reg);
  TEST_ASSERT_FALSE(r.active);
  // An unacked alarm still faults after it resolves: latched (§5.3).
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
}

void test_resolve_unlisted_is_noop() {
  AlertRegistry reg;
  uint32_t      c = reg.changeSeq();
  reg.resolve(AlertId::LampAge, at(1));
  TEST_ASSERT_EQUAL_UINT32(c, reg.changeSeq());
  TEST_ASSERT_EQUAL(0, reg.listedCount());
}

void test_safety_raise_is_always_alarm() {
  AlertRegistry reg;
  reg.raise(AlertId::UvSenseFault, Severity::Warning, "ready with UV off", at(1));
  TEST_ASSERT_TRUE(first(reg).severity == Severity::Alarm);
}

// --- rate limiting -----------------------------------------------------------------------

void test_repeat_raise_folds_without_notifying() {
  AlertRegistry reg;
  reg.raise(AlertId::ModbusComm, Severity::Alarm, "timeout 1", at(10, 1000));
  uint32_t n = reg.notifySeq();
  uint32_t c = reg.changeSeq();
  for (int i = 0; i < 5; ++i) {
    reg.resolve(AlertId::ModbusComm, at(11 + 2 * i));
    reg.raise(AlertId::ModbusComm, Severity::Alarm, "timeout 2", at(12 + 2 * i, 2000 + i));
  }
  TEST_ASSERT_EQUAL_UINT32(n, reg.notifySeq());
  TEST_ASSERT_TRUE(reg.changeSeq() > c);
  AlertRecord r = first(reg);
  TEST_ASSERT_EQUAL_UINT16(6, r.count);
  TEST_ASSERT_TRUE(r.active);
  TEST_ASSERT_EQUAL_UINT32(10, r.raised_mono_s);
  TEST_ASSERT_EQUAL_INT64(1000, r.raised_unix_s);
  TEST_ASSERT_EQUAL_UINT32(20, r.last_mono_s);
  TEST_ASSERT_EQUAL_INT64(2004, r.last_unix_s);
  TEST_ASSERT_EQUAL_STRING("timeout 2", r.reason);
  TEST_ASSERT_EQUAL(1, reg.listedCount());
}

void test_count_saturates() {
  AlertRegistry reg;
  for (uint32_t i = 0; i < 70000; ++i) reg.raise(AlertId::ModbusComm, Severity::Alarm, "x", at(i));
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, first(reg).count);
}

void test_severity_rise_notifies_and_needs_new_ack() {
  AlertRegistry reg;
  reg.raise(AlertId::LampAge, Severity::Warning, "Lamp 340 d", at(1));
  TEST_ASSERT_TRUE(reg.ack(AlertId::LampAge, AckSource::Remote, at(2)) == AckResult::Ok);
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Attention);
  uint32_t n = reg.notifySeq();

  reg.raise(AlertId::LampAge, Severity::Warning, "Lamp 341 d", at(3));
  TEST_ASSERT_EQUAL_UINT32(n, reg.notifySeq());
  TEST_ASSERT_TRUE(first(reg).acked);

  reg.raise(AlertId::LampAge, Severity::Alarm, "Lamp 366 d", at(4));
  TEST_ASSERT_EQUAL_UINT32(n + 1, reg.notifySeq());
  AlertRecord r = first(reg);
  TEST_ASSERT_TRUE(r.severity == Severity::Alarm);
  TEST_ASSERT_FALSE(r.acked);
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
}

void test_severity_never_falls_within_a_record() {
  AlertRegistry reg;
  reg.raise(AlertId::LowPressure, Severity::Alarm, "P1 9.0", at(1));
  uint32_t n = reg.notifySeq();
  reg.raise(AlertId::LowPressure, Severity::Warning, "P1 11.0", at(2));
  TEST_ASSERT_TRUE(first(reg).severity == Severity::Alarm);
  TEST_ASSERT_EQUAL_UINT32(n, reg.notifySeq());
}

void test_new_record_after_removal_notifies() {
  AlertRegistry reg;
  reg.raise(AlertId::ConfigReset, Severity::Warning, "schema 1 to 2", at(1));
  uint32_t n = reg.notifySeq();
  reg.resolve(AlertId::ConfigReset, at(2));
  reg.ack(AlertId::ConfigReset, AckSource::Remote, at(3));
  TEST_ASSERT_FALSE(reg.listed(AlertId::ConfigReset));
  reg.raise(AlertId::ConfigReset, Severity::Warning, "again", at(4));
  TEST_ASSERT_EQUAL_UINT32(n + 1, reg.notifySeq());
  TEST_ASSERT_EQUAL_UINT16(1, first(reg).count);
}

// --- ack rules by class ------------------------------------------------------------------

void test_info_ack_of_inactive_record_removes_it() {
  AlertRegistry reg;
  reg.raise(AlertId::UnexpectedReset, Severity::Warning, "watchdog", at(1));
  reg.resolve(AlertId::UnexpectedReset, at(2));
  TEST_ASSERT_TRUE(reg.ack(AlertId::UnexpectedReset, AckSource::Remote, at(3)) == AckResult::Ok);
  TEST_ASSERT_FALSE(reg.listed(AlertId::UnexpectedReset));
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Ok);
}

void test_info_ack_of_active_record_keeps_it_until_resolved() {
  AlertRegistry reg;
  reg.raise(AlertId::PressureSensorP1, Severity::Alarm, "4.0 mA", at(1));
  TEST_ASSERT_TRUE(reg.ack(AlertId::PressureSensorP1, AckSource::Panel, at(2)) == AckResult::Ok);
  TEST_ASSERT_TRUE(reg.listed(AlertId::PressureSensorP1));
  TEST_ASSERT_TRUE(first(reg).acked);
  // An acked alarm still active is attention, not fault (§5.3).
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Attention);
  // Acking again is harmless.
  TEST_ASSERT_TRUE(reg.ack(AlertId::PressureSensorP1, AckSource::Remote, at(3)) == AckResult::Ok);
  reg.resolve(AlertId::PressureSensorP1, at(4));
  TEST_ASSERT_FALSE(reg.listed(AlertId::PressureSensorP1));
}

void test_ack_unlisted_is_not_listed() {
  AlertRegistry reg;
  TEST_ASSERT_TRUE(reg.ack(AlertId::LampAge, AckSource::Remote, at(1)) == AckResult::NotListed);
  TEST_ASSERT_TRUE(reg.ack(AlertId::UvFault, AckSource::Remote, at(1)) == AckResult::NotListed);
  TEST_ASSERT_TRUE(reg.ack(AlertId::Count, AckSource::Remote, at(1)) == AckResult::NotListed);
}

void test_remote_ack_cannot_remove_safety_alert() {
  // FR-A6, FR-D7: no MQTT path clears a safety latch.
  for (size_t i = 0; i <= static_cast<size_t>(AlertId::ValveBranchFault) ||
                     static_cast<AlertId>(i) == AlertId::InterlockFault; ++i) {
    AlertRegistry reg;
    AlertId       id = static_cast<AlertId>(i);
    reg.raise(id, Severity::Alarm, "latched", at(1));
    reg.resolve(id, at(2));
    uint32_t c = reg.changeSeq();
    TEST_ASSERT_TRUE(reg.ack(id, AckSource::Remote, at(3)) == AckResult::RequiresPanel);
    TEST_ASSERT_EQUAL_UINT32(c, reg.changeSeq());
    TEST_ASSERT_TRUE(reg.listed(id));
    TEST_ASSERT_FALSE(first(reg).acked);
    TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
  }
}

void test_panel_ack_also_cannot_remove_safety_alert() {
  // The panel clear goes through the interlock, which owns the latch, then clearSafety().
  AlertRegistry reg;
  reg.raise(AlertId::UvFault, Severity::Alarm, "Not ready", at(1));
  TEST_ASSERT_TRUE(reg.ack(AlertId::UvFault, AckSource::Panel, at(2)) == AckResult::RequiresPanel);
  TEST_ASSERT_TRUE(reg.listed(AlertId::UvFault));
}

void test_ack_all_info_skips_safety() {
  AlertRegistry reg;
  reg.raise(AlertId::UvFault, Severity::Alarm, "Not ready", at(1));
  reg.raise(AlertId::LampAge, Severity::Warning, "Lamp 340 d", at(2));
  reg.raise(AlertId::UnexpectedReset, Severity::Warning, "watchdog", at(3));
  reg.resolve(AlertId::UnexpectedReset, at(4));
  TEST_ASSERT_EQUAL(2, reg.ackAllInfo(AckSource::Remote, at(5)));
  TEST_ASSERT_TRUE(reg.listed(AlertId::UvFault));
  TEST_ASSERT_TRUE(reg.listed(AlertId::LampAge));  // still active
  TEST_ASSERT_FALSE(reg.listed(AlertId::UnexpectedReset));
  TEST_ASSERT_FALSE(find(reg, AlertId::UvFault).acked);
  TEST_ASSERT_EQUAL(0, reg.ackAllInfo(AckSource::Remote, at(6)));
}

void test_clear_safety_removes_and_rejects_info() {
  AlertRegistry reg;
  reg.raise(AlertId::ValveCircuitFault, Severity::Alarm, "no 12 V", at(1));
  reg.raise(AlertId::LampAge, Severity::Warning, "Lamp", at(1));
  reg.clearSafety(AlertId::LampAge, at(2));  // not a safety ID: no effect
  TEST_ASSERT_TRUE(reg.listed(AlertId::LampAge));
  reg.clearSafety(AlertId::ValveCircuitFault, at(2));
  TEST_ASSERT_FALSE(reg.listed(AlertId::ValveCircuitFault));
  // Condition still present after the clear: the interlock raises a new record.
  uint32_t n = reg.notifySeq();
  reg.raise(AlertId::ValveCircuitFault, Severity::Alarm, "no 12 V", at(3));
  TEST_ASSERT_EQUAL_UINT32(n + 1, reg.notifySeq());
  TEST_ASSERT_EQUAL_UINT16(1, find(reg, AlertId::ValveCircuitFault).count);
}

void test_sink_interface_reaches_registry() {
  AlertRegistry reg;
  AlertSink&    sink = reg;
  sink.raise(AlertId::ValveBranchFault, Severity::Alarm, "DI 5 dead", at(1));
  sink.resolve(AlertId::ValveBranchFault, at(2));
  TEST_ASSERT_TRUE(reg.listed(AlertId::ValveBranchFault));
  sink.clearSafety(AlertId::ValveBranchFault, at(3));
  TEST_ASSERT_FALSE(reg.listed(AlertId::ValveBranchFault));
}

void test_restore_safety_at_boot() {
  AlertRegistry reg;
  reg.restoreSafety(AlertId::UvFault, 1765000000, at(2, 0));
  reg.restoreSafety(AlertId::LampAge, 1765000000, at(2, 0));  // info: ignored
  TEST_ASSERT_EQUAL(1, reg.listedCount());
  AlertRecord r = first(reg);
  TEST_ASSERT_TRUE(r.id == AlertId::UvFault);
  TEST_ASSERT_EQUAL_INT64(1765000000, r.raised_unix_s);
  TEST_ASSERT_FALSE(r.acked);
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
  TEST_ASSERT_TRUE(reg.ack(AlertId::UvFault, AckSource::Remote, at(3)) == AckResult::RequiresPanel);
  // The interlock re-raises after boot: folds into the restored record.
  reg.raise(AlertId::UvFault, Severity::Alarm, "Not ready", at(5));
  TEST_ASSERT_EQUAL_UINT16(2, first(reg).count);
  TEST_ASSERT_EQUAL_INT64(1765000000, first(reg).raised_unix_s);
}

// --- log-only ----------------------------------------------------------------------------

void test_log_only_is_listed_not_notified_not_rolled_up() {
  AlertRegistry reg;
  uint32_t      n = reg.notifySeq();
  reg.raise(AlertId::PumpDryRun, Severity::Alarm, "no current rise", at(1));
  TEST_ASSERT_TRUE(reg.listed(AlertId::PumpDryRun));
  TEST_ASSERT_TRUE(first(reg).log_only);
  TEST_ASSERT_EQUAL_UINT32(n, reg.notifySeq());
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Ok);
  TEST_ASSERT_EQUAL_STRING("OK", reason_of(reg).c_str());
  TEST_ASSERT_FALSE(reg.forceAlertPage());
}

void test_set_log_only() {
  AlertRegistry reg;
  TEST_ASSERT_FALSE(reg.setLogOnly(AlertId::UvFault, true));  // safety: refused
  TEST_ASSERT_FALSE(reg.logOnly(AlertId::UvFault));
  reg.raise(AlertId::PumpDryRun, Severity::Alarm, "dry", at(1));
  TEST_ASSERT_TRUE(reg.setLogOnly(AlertId::PumpDryRun, false));  // Phase 3
  TEST_ASSERT_FALSE(first(reg).log_only);
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
  TEST_ASSERT_TRUE(reg.setLogOnly(AlertId::LampAge, true));
  uint32_t n = reg.notifySeq();
  reg.raise(AlertId::LampAge, Severity::Alarm, "Lamp", at(2));
  TEST_ASSERT_EQUAL_UINT32(n, reg.notifySeq());
}

// --- roll-up and order -------------------------------------------------------------------

void test_rollup_levels() {
  AlertRegistry reg;
  reg.raise(AlertId::PressureSensorP2, Severity::Warning, "open loop", at(1));
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Attention);
  TEST_ASSERT_FALSE(reg.forceAlertPage());
  reg.raise(AlertId::ModbusComm, Severity::Alarm, "timeout", at(2));
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Fault);
  TEST_ASSERT_TRUE(reg.forceAlertPage());
  reg.resolve(AlertId::ModbusComm, at(3));
  reg.ack(AlertId::ModbusComm, AckSource::Remote, at(4));
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Attention);
  reg.resolve(AlertId::PressureSensorP2, at(5));  // inactive unacked warning: still listed
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Attention);
  reg.ack(AlertId::PressureSensorP2, AckSource::Remote, at(6));
  TEST_ASSERT_TRUE(reg.rollup() == Rollup::Ok);
}

void test_order_most_severe_then_newest() {
  AlertRegistry reg;
  reg.raise(AlertId::PumpOverload, Severity::Alarm, "log only", at(50));   // rank 3
  reg.raise(AlertId::LampAge, Severity::Warning, "warn old", at(10));      // rank 2
  reg.raise(AlertId::ConfigReset, Severity::Warning, "warn new", at(20));  // rank 2
  reg.raise(AlertId::ModbusComm, Severity::Alarm, "alarm", at(5));         // rank 1
  reg.raise(AlertId::UvSenseFault, Severity::Alarm, "old safety", at(1));  // rank 0
  reg.raise(AlertId::UvFault, Severity::Alarm, "new safety", at(2));       // rank 0

  AlertRecord out[kAlertCount];
  TEST_ASSERT_EQUAL(6, reg.snapshot(out, kAlertCount));
  const AlertId want[] = {AlertId::UvFault,     AlertId::UvSenseFault, AlertId::ModbusComm,
                          AlertId::ConfigReset, AlertId::LampAge,      AlertId::PumpOverload};
  for (size_t i = 0; i < 6; ++i) TEST_ASSERT_EQUAL_UINT8(want[i], out[i].id);

  // A refold makes a record newest within its rank.
  reg.raise(AlertId::UvSenseFault, Severity::Alarm, "again", at(60));
  reg.snapshot(out, kAlertCount);
  TEST_ASSERT_TRUE(out[0].id == AlertId::UvSenseFault);

  // Snapshot copies at most max and still returns the true count.
  AlertRecord two[2];
  TEST_ASSERT_EQUAL(6, reg.snapshot(two, 2));
}

void test_rollup_reason_text() {
  AlertRegistry reg;
  reg.raise(AlertId::LowPressure, Severity::Warning, "P1 11.4 psi, below 12.0", at(1));
  TEST_ASSERT_EQUAL_STRING("Low pressure: P1 11.4 psi, below 12.0", reason_of(reg).c_str());

  reg.raise(AlertId::UvFault, Severity::Alarm, "Not ready 300 s after warm-up", at(2));
  TEST_ASSERT_EQUAL_STRING("UV fault latched: not ready 300 s after warm-up. Clear at the panel",
                           reason_of(reg).c_str());

  AlertRegistry empty_reason;
  empty_reason.raise(AlertId::ValveBranchFault, Severity::Alarm, "", at(1));
  TEST_ASSERT_EQUAL_STRING("Valve branch fault latched. Clear at the panel",
                           reason_of(empty_reason).c_str());

  char small[8];
  TEST_ASSERT_EQUAL(7, reg.rollupReason(small, sizeof small));
  TEST_ASSERT_EQUAL_STRING("UV faul", small);
}

void test_wire_names() {
  TEST_ASSERT_EQUAL_STRING("ok", wire(Rollup::Ok));
  TEST_ASSERT_EQUAL_STRING("attention", wire(Rollup::Attention));
  TEST_ASSERT_EQUAL_STRING("fault", wire(Rollup::Fault));
  TEST_ASSERT_EQUAL_STRING("safety", wire(AlertClass::Safety));
  TEST_ASSERT_EQUAL_STRING("info", wire(AlertClass::Info));
  TEST_ASSERT_EQUAL_STRING("warning", wire(Severity::Warning));
  TEST_ASSERT_EQUAL_STRING("alarm", wire(Severity::Alarm));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_catalog_matches_contract);
  RUN_TEST(test_log_only_defaults_are_the_2_to_3_set);
  RUN_TEST(test_empty_registry_is_ok);
  RUN_TEST(test_raise_records_timestamps_and_reason);
  RUN_TEST(test_reason_is_truncated_to_63_bytes);
  RUN_TEST(test_resolve_keeps_record_listed);
  RUN_TEST(test_resolve_unlisted_is_noop);
  RUN_TEST(test_safety_raise_is_always_alarm);
  RUN_TEST(test_repeat_raise_folds_without_notifying);
  RUN_TEST(test_count_saturates);
  RUN_TEST(test_severity_rise_notifies_and_needs_new_ack);
  RUN_TEST(test_severity_never_falls_within_a_record);
  RUN_TEST(test_new_record_after_removal_notifies);
  RUN_TEST(test_info_ack_of_inactive_record_removes_it);
  RUN_TEST(test_info_ack_of_active_record_keeps_it_until_resolved);
  RUN_TEST(test_ack_unlisted_is_not_listed);
  RUN_TEST(test_remote_ack_cannot_remove_safety_alert);
  RUN_TEST(test_panel_ack_also_cannot_remove_safety_alert);
  RUN_TEST(test_ack_all_info_skips_safety);
  RUN_TEST(test_clear_safety_removes_and_rejects_info);
  RUN_TEST(test_sink_interface_reaches_registry);
  RUN_TEST(test_restore_safety_at_boot);
  RUN_TEST(test_log_only_is_listed_not_notified_not_rolled_up);
  RUN_TEST(test_set_log_only);
  RUN_TEST(test_rollup_levels);
  RUN_TEST(test_order_most_severe_then_newest);
  RUN_TEST(test_rollup_reason_text);
  RUN_TEST(test_wire_names);
  return UNITY_END();
}

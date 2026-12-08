// SPDX-License-Identifier: MIT
//
// FW-02: monotonic time apart from wall-clock time (PRD §7.4), on the host.

#include <unity.h>

#include "clock/clock.h"

using namespace aqualink::clock;

void setUp() {}
void tearDown() {}

constexpr int64_t kT0 = 1765000000;  // 2025-12-06

void test_mono_counts_from_first_tick() {
  Clock c;
  c.update(1500);
  TEST_ASSERT_EQUAL_UINT64(1500, c.monoMs());
  c.update(4500);
  TEST_ASSERT_EQUAL_UINT32(4, c.monoS());
}

void test_mono_survives_tick_wrap() {
  Clock c;
  c.update(0xFFFFF000u);
  uint64_t before = c.monoMs();
  c.update(0x00001000u);  // wrapped: 0x2000 ms later
  TEST_ASSERT_EQUAL_UINT64(before + 0x2000, c.monoMs());
  // Past 49.7 days, seconds keep rising.
  for (int i = 0; i < 3; ++i) {
    c.update(0x80000000u);
    c.update(0x00000000u);
  }
  TEST_ASSERT_TRUE(c.monoMs() > 0x100000000ull);
}

void test_wall_unknown_until_set() {
  Clock c;
  c.update(1000);
  TEST_ASSERT_FALSE(c.wallKnown());
  TEST_ASSERT_EQUAL_INT64(0, c.unixS());
  TEST_ASSERT_EQUAL_INT64(0, c.now().unix_s);
  TEST_ASSERT_EQUAL_UINT32(1, c.now().mono_s);
}

void test_wall_rejects_implausible_time() {
  Clock c;
  c.update(0);
  TEST_ASSERT_FALSE(c.setWall(946684800, WallSource::Rtc));  // 2000: RTC lost its backup
  TEST_ASSERT_FALSE(c.setWall(kT0, WallSource::None));
  TEST_ASSERT_FALSE(c.wallKnown());
}

void test_wall_advances_with_mono() {
  Clock c;
  c.update(10000);
  TEST_ASSERT_TRUE(c.setWall(kT0, WallSource::Rtc));
  c.update(70000);
  TEST_ASSERT_EQUAL_INT64(kT0 + 60, c.unixS());
  TEST_ASSERT_TRUE(c.wallSource() == WallSource::Rtc);
}

void test_ntp_step_moves_wall_not_mono() {
  Clock c;
  c.update(0);
  c.setWall(kT0, WallSource::Rtc);
  c.update(100000);
  uint64_t mono = c.monoMs();
  int64_t  step = 0;
  TEST_ASSERT_TRUE(c.setWall(kT0 + 100 - 3600, WallSource::Ntp, &step));  // RTC an hour fast
  TEST_ASSERT_EQUAL_INT64(-3600, step);
  TEST_ASSERT_EQUAL_UINT64(mono, c.monoMs());
  TEST_ASSERT_EQUAL_INT64(kT0 + 100 - 3600, c.unixS());
  c.update(110000);
  TEST_ASSERT_EQUAL_UINT32(110, c.monoS());
  TEST_ASSERT_EQUAL_INT64(kT0 + 110 - 3600, c.unixS());
}

void test_first_set_reports_no_step_and_clear_forgets() {
  Clock   c;
  int64_t step = 99;
  c.update(0);
  c.setWall(kT0, WallSource::Console, &step);
  TEST_ASSERT_EQUAL_INT64(0, step);
  c.clearWall();
  TEST_ASSERT_FALSE(c.wallKnown());
  TEST_ASSERT_EQUAL_INT64(0, c.unixS());
  TEST_ASSERT_EQUAL_STRING("none", wire(c.wallSource()));
  TEST_ASSERT_EQUAL_STRING("ntp", wire(WallSource::Ntp));
}

void test_unix_from_utc() {
  TEST_ASSERT_EQUAL_INT64(0, unix_from_utc(1970, 1, 1, 0, 0, 0));
  TEST_ASSERT_EQUAL_INT64(1735689600, unix_from_utc(2025, 1, 1, 0, 0, 0));
  TEST_ASSERT_EQUAL_INT64(1709210096, unix_from_utc(2024, 2, 29, 12, 34, 56));
  TEST_ASSERT_EQUAL_INT64(1798761599, unix_from_utc(2026, 12, 31, 23, 59, 59));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_mono_counts_from_first_tick);
  RUN_TEST(test_mono_survives_tick_wrap);
  RUN_TEST(test_wall_unknown_until_set);
  RUN_TEST(test_wall_rejects_implausible_time);
  RUN_TEST(test_wall_advances_with_mono);
  RUN_TEST(test_ntp_step_moves_wall_not_mono);
  RUN_TEST(test_first_set_reports_no_step_and_clear_forgets);
  RUN_TEST(test_unix_from_utc);
  return UNITY_END();
}

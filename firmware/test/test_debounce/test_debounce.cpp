// SPDX-License-Identifier: MIT
//
// FW-05: digital input debounce (FR-DI3), on the host.

#include <unity.h>

#include "board/debounce.h"

using aqualink::debounce::Debouncer;
using aqualink::debounce::kDefaultSamples;
using aqualink::debounce::kMaxReadFailures;

void setUp() {}
void tearDown() {}

namespace {
void feed(Debouncer& d, uint8_t raw, int n) {
  for (int i = 0; i < n; ++i) d.sample(raw);
}
constexpr uint8_t kDi5 = 1u << 4;
constexpr uint8_t kDi1 = 1u << 0;
}  // namespace

void test_invalid_until_settled() {
  Debouncer d;
  d.sample(0xFF);
  TEST_ASSERT_EQUAL_HEX8(0x00, d.valid());
  TEST_ASSERT_EQUAL_HEX8(0x00, d.levels());
  d.sample(0xFF);  // DI 5 settles at 2
  TEST_ASSERT_EQUAL_HEX8(kDi5, d.valid());
  TEST_ASSERT_TRUE(d.level(4));
  feed(d, 0xFF, 3);  // the rest at 5
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.valid());
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.levels());
}

void test_change_needs_consecutive_agreeing_samples() {
  Debouncer d;
  feed(d, 0x00, 5);
  feed(d, kDi1, 4);
  TEST_ASSERT_FALSE(d.level(0));
  d.sample(kDi1);
  TEST_ASSERT_TRUE(d.level(0));
}

void test_bounce_restarts_the_count() {
  Debouncer d;
  feed(d, 0x00, 5);
  for (int i = 0; i < 20; ++i) d.sample(i % 3 == 2 ? 0x00 : kDi1);  // chatter
  TEST_ASSERT_FALSE(d.level(0));
  feed(d, kDi1, 5);
  TEST_ASSERT_TRUE(d.level(0));
}

void test_single_glitch_is_ignored() {
  Debouncer d;
  feed(d, 0xFF, 5);
  const uint32_t seq = d.changeSeq();
  d.sample(0x00);
  feed(d, 0xFF, 10);
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.levels());
  TEST_ASSERT_EQUAL_UINT32(seq, d.changeSeq());
}

void test_branch_is_faster_than_valve_contacts() {
  Debouncer d;
  feed(d, kDi5 | kDi1, 5);
  feed(d, 0x00, 2);
  TEST_ASSERT_FALSE(d.level(4));  // DI 5 dropped
  TEST_ASSERT_TRUE(d.level(0));   // DI 1 not yet
  TEST_ASSERT_TRUE(kDefaultSamples[4] < kDefaultSamples[0]);
  TEST_ASSERT_TRUE(kDefaultSamples[4] < kDefaultSamples[1]);
}

void test_change_seq_bumps_on_change() {
  Debouncer d;
  uint32_t  seq = d.changeSeq();
  feed(d, 0x00, 5);
  TEST_ASSERT_NOT_EQUAL(seq, d.changeSeq());
  seq = d.changeSeq();
  feed(d, kDi1, 5);
  TEST_ASSERT_EQUAL_UINT32(seq + 1, d.changeSeq());
}

void test_read_failures_hold_then_invalidate() {
  Debouncer d;
  feed(d, 0xFF, 5);
  for (uint16_t i = 0; i + 1 < kMaxReadFailures; ++i) d.readFailed();
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.valid());  // held
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.levels());
  d.readFailed();
  TEST_ASSERT_EQUAL_HEX8(0x00, d.valid());
  TEST_ASSERT_EQUAL_HEX8(0x00, d.levels());
  TEST_ASSERT_EQUAL_UINT32(kMaxReadFailures, d.totalFailures());

  // Reads come back: valid again only after settling.
  d.sample(0xFF);
  TEST_ASSERT_EQUAL_HEX8(0x00, d.valid());
  TEST_ASSERT_EQUAL_UINT16(0, d.consecutiveFailures());
  feed(d, 0xFF, 4);
  TEST_ASSERT_EQUAL_HEX8(0xFF, d.valid());
}

void test_custom_samples_and_zero_means_one() {
  const uint8_t s[8] = {0, 1, 3, 3, 3, 3, 3, 3};
  Debouncer     d(s);
  d.sample(0x03);
  TEST_ASSERT_EQUAL_HEX8(0x03, d.valid());
  TEST_ASSERT_EQUAL_HEX8(0x03, d.levels());
}

void test_out_of_range_index() {
  Debouncer d;
  feed(d, 0xFF, 5);
  TEST_ASSERT_FALSE(d.level(8));
  TEST_ASSERT_FALSE(d.isValid(8));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_invalid_until_settled);
  RUN_TEST(test_change_needs_consecutive_agreeing_samples);
  RUN_TEST(test_bounce_restarts_the_count);
  RUN_TEST(test_single_glitch_is_ignored);
  RUN_TEST(test_branch_is_faster_than_valve_contacts);
  RUN_TEST(test_change_seq_bumps_on_change);
  RUN_TEST(test_read_failures_hold_then_invalidate);
  RUN_TEST(test_custom_samples_and_zero_means_one);
  RUN_TEST(test_out_of_range_index);
  return UNITY_END();
}

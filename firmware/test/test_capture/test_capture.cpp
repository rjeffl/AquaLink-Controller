// SPDX-License-Identifier: MIT
//
// FW-33: the capture slot records nothing. FW-17 replaces this.

#include <unity.h>

#include <cmath>

#include "storage/capture.h"

using namespace aqualink;

void setUp() {}
void tearDown() {}

void test_unbuilt_records_nothing() {
  capture::Recorder c;
  c.sample(analog::Frame{});
  c.tick(1000, clock::Now{1, 0});
  TEST_ASSERT_FALSE(c.view().running);
  TEST_ASSERT_EQUAL(0, c.view().frames);
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_records_nothing);
  return UNITY_END();
}

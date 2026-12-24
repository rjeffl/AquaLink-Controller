// SPDX-License-Identifier: MIT
//
// FW-33: the temperature slot reads unknown. FW-24 replaces this.

#include <unity.h>

#include <cmath>

#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/temperature.h"

using namespace aqualink;

void setUp() {}
void tearDown() {}

void test_unbuilt_reads_unknown() {
  config::Config        cfg;
  alerts::AlertRegistry reg;
  analog::FrontEnd      fe(cfg, reg);
  temperature::Monitor  m(cfg, reg, fe);
  m.sample(analog::Frame{});
  m.tick(1000, clock::Now{1, 0});
  for (const temperature::Reading& r : m.view().p) {
    TEST_ASSERT_TRUE(std::isnan(r.f));
    TEST_ASSERT_TRUE(r.fault == temperature::Fault::None);
  }
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_reads_unknown);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-33: the Droplet slot reads unknown. FW-13 replaces this.

#include <unity.h>

#include <cmath>

#include "comms/droplet.h"
#include "config/config.h"

using namespace aqualink;

void setUp() {}
void tearDown() {}

void test_unbuilt_reads_unknown() {
  config::Config   cfg;
  droplet::Monitor m(cfg);
  m.tick(droplet::Inputs{}, clock::Now{1, 0});
  const droplet::View v = m.view();
  TEST_ASSERT_EQUAL(-1, v.fresh);
  TEST_ASSERT_TRUE(std::isnan(v.flow_gpm));
  TEST_ASSERT_FALSE(v.flow_gpm == 0);  // unknown is never "no flow"
  TEST_ASSERT_EQUAL(0, v.interval.seq);
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_reads_unknown);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-33: the mains slot reads unknown and decides nothing. FW-15 replaces this.

#include <unity.h>

#include <cmath>

#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/power.h"

using namespace aqualink;

void setUp() {}
void tearDown() {}

namespace {
class NoFlash : public storage::Backend {
 public:
  bool read(const char*, uint8_t*, size_t, size_t* len) override { *len = 0; return false; }
  bool write(const char*, const uint8_t*, size_t) override { ++writes; return true; }
  bool erase(const char*) override { return true; }
  int  writes = 0;
};
}  // namespace

void test_unbuilt_reads_unknown() {
  config::Config        cfg;
  NoFlash               be;
  alerts::AlertRegistry reg;
  power::Monitor        m(cfg, be, reg);
  m.begin(clock::Now{0, 0});
  for (uint32_t t = 0; t < 600; ++t) m.tick(power::Inputs{t * 1000, 0}, clock::Now{t, 0});  // mains out
  const power::View v = m.view();
  TEST_ASSERT_EQUAL(-1, v.mains);
  TEST_ASSERT_EQUAL(-1, v.mains_loss_shutdown);
  TEST_ASSERT_TRUE(std::isnan(v.vin_v));
  TEST_ASSERT_TRUE(reg.rollup() == alerts::Rollup::Ok);
  TEST_ASSERT_EQUAL(0, be.writes);
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_reads_unknown);
  return UNITY_END();
}

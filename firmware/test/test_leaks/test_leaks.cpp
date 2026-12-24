// SPDX-License-Identifier: MIT
//
// FW-33: the leak slot reads unknown. FW-16 replaces this.

#include <unity.h>

#include <cmath>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/leaks.h"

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
  leaks::Monitor        m(cfg, be, reg);
  m.begin(clock::Now{0, 0});
  m.tick(leaks::Inputs{}, clock::Now{1, 0});
  const leaks::View v = m.view();
  TEST_ASSERT_EQUAL(-1, v.unmetered_draw);
  TEST_ASSERT_EQUAL(-1, v.hydrant);
  TEST_ASSERT_TRUE(std::isnan(v.decay_psi_min));
  TEST_ASSERT_FALSE(v.away.have);
  // Its inputs start unknown too.
  const leaks::Inputs in;
  TEST_ASSERT_EQUAL(-1, in.droplet.fresh);
  TEST_ASSERT_EQUAL(-1, in.pump_on);
  TEST_ASSERT_FALSE(in.pressure.p[0].valid);
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_reads_unknown);
  return UNITY_END();
}

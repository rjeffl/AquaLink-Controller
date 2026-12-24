// SPDX-License-Identifier: MIT
//
// FW-33: the pump slot reads unknown. FW-14 replaces this.

#include <unity.h>

#include <cmath>

#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/pump.h"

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
  analog::FrontEnd      fe(cfg, reg);
  pump::Monitor         m(cfg, be, reg, fe);
  m.begin(clock::Now{0, 0});
  m.sample(analog::Frame{});
  m.tick(pump::Inputs{}, clock::Now{1, 0});
  const pump::View v = m.view();
  TEST_ASSERT_TRUE(v.source == pump::Source::Di4);
  TEST_ASSERT_EQUAL(-1, v.running);
  TEST_ASSERT_EQUAL(-1, v.ct_valid);
  TEST_ASSERT_TRUE(std::isnan(v.current_a));
  TEST_ASSERT_TRUE(m.forget(clock::Now{2, 0}));
  TEST_ASSERT_TRUE(m.flush(clock::Now{2, 0}));
  TEST_ASSERT_EQUAL(0, be.writes);
}


int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unbuilt_reads_unknown);
  return UNITY_END();
}

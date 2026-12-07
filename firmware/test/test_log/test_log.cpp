// SPDX-License-Identifier: MIT
//
// FW-01: the logger's format, level filter and parsing (FR-DX5), on the host.

#include <unity.h>

#include <cstring>
#include <string>

#include "log/log.h"

using aqualink::log::Level;
namespace lg = aqualink::log;

namespace {

std::string g_out;
int         g_lines = 0;
uint32_t    g_now   = 0;

void capture(const char* line, size_t len) {
  g_out.assign(line, len);
  ++g_lines;
}
uint32_t fake_clock() { return g_now; }

}  // namespace

void setUp() {
  g_out.clear();
  g_lines = 0;
  g_now   = 0;
  lg::set_sink(capture);
  lg::set_clock(fake_clock);
  lg::set_level(Level::Info);
}
void tearDown() {}

void test_format_line_shape() {
  char         buf[64];
  const size_t n = lg::format_line(buf, sizeof(buf), 12345, Level::Info, "boot", "reset=%s", "power_on");
  TEST_ASSERT_EQUAL_STRING("12.345 I boot: reset=power_on\n", buf);
  TEST_ASSERT_EQUAL(std::strlen(buf), n);
}

void test_format_line_truncates_with_marker() {
  char         buf[16];
  const size_t n = lg::format_line(buf, sizeof(buf), 0, Level::Warn, "t", "%s", "abcdefghijklmnop");
  TEST_ASSERT_EQUAL(sizeof(buf) - 1, n);
  TEST_ASSERT_EQUAL_STRING("0.000 W t: ab~\n", buf);
}

void test_format_line_tiny_buffer() {
  char buf[2] = {'x', 'x'};
  TEST_ASSERT_EQUAL(1, lg::format_line(buf, sizeof(buf), 0, Level::Info, "t", "msg"));
  TEST_ASSERT_EQUAL_STRING("\n", buf);
}

void test_level_filter() {
  LOG_D("t", "hidden");
  TEST_ASSERT_EQUAL(0, g_lines);
  LOG_W("t", "shown");
  TEST_ASSERT_EQUAL(1, g_lines);
  lg::set_level(Level::Trace);
  LOG_T("t", "now shown");
  TEST_ASSERT_EQUAL(2, g_lines);
  lg::set_level(Level::Error);
  LOG_W("t", "hidden again");
  TEST_ASSERT_EQUAL(2, g_lines);
}

void test_write_uses_clock() {
  g_now = 61002;
  LOG_E("valve", "fault=%d", 1);
  TEST_ASSERT_EQUAL_STRING("61.002 E valve: fault=1\n", g_out.c_str());
}

void test_write_without_sink_is_safe() {
  lg::set_sink(nullptr);
  LOG_E("t", "nowhere");
  TEST_ASSERT_EQUAL(0, g_lines);
}

void test_parse_level() {
  Level lv = Level::Info;
  TEST_ASSERT_TRUE(lg::parse_level("DEBUG", &lv));
  TEST_ASSERT_EQUAL(Level::Debug, lv);
  TEST_ASSERT_TRUE(lg::parse_level("trace", &lv));
  TEST_ASSERT_EQUAL(Level::Trace, lv);
  TEST_ASSERT_FALSE(lg::parse_level("verbose", &lv));
  TEST_ASSERT_FALSE(lg::parse_level("errorerror", &lv));
  TEST_ASSERT_FALSE(lg::parse_level(nullptr, &lv));
  TEST_ASSERT_EQUAL(Level::Trace, lv);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_format_line_shape);
  RUN_TEST(test_format_line_truncates_with_marker);
  RUN_TEST(test_format_line_tiny_buffer);
  RUN_TEST(test_level_filter);
  RUN_TEST(test_write_uses_clock);
  RUN_TEST(test_write_without_sink_is_safe);
  RUN_TEST(test_parse_level);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-06: serial console line parsing. No command clears a latch.

#include <unity.h>

#include "config/config.h"
#include "logic/interlock.h"
#include "service/console_cmd.h"

#include <string>

using namespace aqualink;
using console::Kind;
using console::parse;

void setUp() {}
void tearDown() {}

void test_basic_commands() {
  TEST_ASSERT_EQUAL(Kind::None, parse("").kind);
  TEST_ASSERT_EQUAL(Kind::None, parse("   \r").kind);
  TEST_ASSERT_EQUAL(Kind::Status, parse("status").kind);
  TEST_ASSERT_EQUAL(Kind::Status, parse("  status\r").kind);
  TEST_ASSERT_EQUAL(Kind::Help, parse("help").kind);
  TEST_ASSERT_EQUAL(Kind::Reboot, parse("reboot").kind);
}

void test_uv_and_valve() {
  auto c = parse("uv on");
  TEST_ASSERT_EQUAL(Kind::Uv, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(interlock::UvCmd::On), c.arg);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(interlock::UvCmd::Auto), parse("uv auto").arg);
  c = parse("valve  open");
  TEST_ASSERT_EQUAL(Kind::Valve, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(interlock::ValveCmd::OpenRequest), c.arg);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("valve force").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("uv").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("uv on now").kind);
}

void test_ack_and_lamp() {
  auto c = parse("ack lamp_age");
  TEST_ASSERT_EQUAL(Kind::Ack, c.kind);
  TEST_ASSERT_EQUAL(alerts::AlertId::LampAge, c.alert);
  TEST_ASSERT_EQUAL(Kind::AckAll, parse("ack all").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("ack nothing_here").kind);
  TEST_ASSERT_EQUAL(Kind::LampReplaced, parse("lamp replaced").kind);
}

void test_control_needs_confirm() {
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("control auto").kind);
  auto c = parse("control auto confirm");
  TEST_ASSERT_EQUAL(Kind::Control, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(config::ControlMode::Auto), c.arg);
}

void test_sim_knobs() {
  auto c = parse("sim lamp bad");
  TEST_ASSERT_EQUAL(Kind::Sim, c.kind);
  TEST_ASSERT_EQUAL(console::SimKnob::Lamp, c.knob);
  TEST_ASSERT_EQUAL(0, c.arg);
  c = parse("sim fuse ok");
  TEST_ASSERT_EQUAL(console::SimKnob::Fuse, c.knob);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("sim lamp ok").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("sim valve open").kind);
}

void test_nothing_parses_as_a_clear() {
  const char* tries[] = {"clear",       "clear all", "panel clear", "reset uv_fault",
                         "ack uv_fault x", "uv clear",  "valve clear", "sim clear on"};
  for (const char* t : tries) {
    const Kind k = parse(t).kind;
    TEST_ASSERT_TRUE_MESSAGE(k == Kind::Unknown, t);
  }
  // "ack uv_fault" parses, and the registry refuses it (RequiresPanel); see test_controller.
  TEST_ASSERT_EQUAL(Kind::Ack, parse("ack uv_fault").kind);
}

void test_net_commands() {
  auto c = parse("net wifi home-net s3cret!");
  TEST_ASSERT_EQUAL(Kind::NetWifi, c.kind);
  TEST_ASSERT_EQUAL_STRING("home-net", c.s1);
  TEST_ASSERT_EQUAL_STRING("s3cret!", c.s2);
  TEST_ASSERT_EQUAL_STRING("", parse("net wifi open-net").s2);
  c = parse("net mqtt 192.0.2.10 1883 aqualink pw");
  TEST_ASSERT_EQUAL(Kind::NetMqtt, c.kind);
  TEST_ASSERT_EQUAL_STRING("192.0.2.10", c.s1);
  TEST_ASSERT_EQUAL_UINT16(1883, c.port);
  TEST_ASSERT_EQUAL_STRING("aqualink", c.s2);
  TEST_ASSERT_EQUAL_STRING("pw", c.s3);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 0 user pw").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 70000 user pw").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 18x3 user pw").kind);
  TEST_ASSERT_EQUAL(Kind::NetShow, parse("net show").kind);
  std::string long_ssid = "net wifi " + std::string(33, 's');
  TEST_ASSERT_EQUAL(Kind::Unknown, parse(long_ssid.c_str()).kind);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_basic_commands);
  RUN_TEST(test_uv_and_valve);
  RUN_TEST(test_ack_and_lamp);
  RUN_TEST(test_control_needs_confirm);
  RUN_TEST(test_sim_knobs);
  RUN_TEST(test_nothing_parses_as_a_clear);
  RUN_TEST(test_net_commands);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-06: serial console line parsing. No command clears a latch.

#include <unity.h>

#include "config/config.h"
#include "log/log.h"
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

void test_reset_settings() {
  TEST_ASSERT_EQUAL(Kind::ResetShow, parse("reset show").kind);
  auto c = parse("reset uv off confirm");
  TEST_ASSERT_EQUAL(Kind::ResetUv, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(config::UvReset::Off), c.arg);
  c = parse("reset valve hold confirm");
  TEST_ASSERT_EQUAL(Kind::ResetValve, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(config::ValveReset::Hold), c.arg);
  for (const char* bad : {"reset", "reset uv off", "reset valve hold", "reset uv reopen confirm",
                          "reset valve off confirm", "reset valve hold now",
                          "reset show confirm", "reset all off confirm"}) {
    TEST_ASSERT_EQUAL_MESSAGE(Kind::Unknown, parse(bad).kind, bad);
  }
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
                         "ack uv_fault x", "uv clear",  "valve clear", "sim clear on",
                         "clear confirm", "panel clear confirm", "latch clear confirm"};
  for (const char* t : tries) {
    const Kind k = parse(t).kind;
    TEST_ASSERT_TRUE_MESSAGE(k == Kind::Unknown, t);
  }
  // "ack uv_fault" parses, and the registry refuses it (RequiresPanel); see test_controller.
  TEST_ASSERT_EQUAL(Kind::Ack, parse("ack uv_fault").kind);
}

void test_net_commands() {
  auto c = parse("net wifi home-net s3cret! confirm");
  TEST_ASSERT_EQUAL(Kind::NetWifi, c.kind);
  TEST_ASSERT_EQUAL_STRING("home-net", c.s1);
  TEST_ASSERT_EQUAL_STRING("s3cret!", c.s2);
  TEST_ASSERT_EQUAL_STRING("", parse("net wifi open-net confirm").s2);
  c = parse("net mqtt 192.0.2.10 1883 aqualink pw confirm");
  TEST_ASSERT_EQUAL(Kind::NetMqtt, c.kind);
  TEST_ASSERT_EQUAL_STRING("192.0.2.10", c.s1);
  TEST_ASSERT_EQUAL_UINT16(1883, c.port);
  TEST_ASSERT_EQUAL_STRING("aqualink", c.s2);
  TEST_ASSERT_EQUAL_STRING("pw", c.s3);
  TEST_ASSERT_EQUAL_STRING("", parse("net mqtt host 1883 aqualink confirm").s3);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 0 user pw confirm").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 70000 user pw confirm").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("net mqtt host 18x3 user pw confirm").kind);
  TEST_ASSERT_EQUAL(Kind::NetShow, parse("net show").kind);
  std::string long_ssid = "net wifi " + std::string(33, 's') + " confirm";
  TEST_ASSERT_EQUAL(Kind::Unknown, parse(long_ssid.c_str()).kind);
}

// FW-19: credentials, device ID and the console password need `confirm` (FR-DX6).
void test_guarded_commands_need_confirm() {
  const char* unguarded[] = {"net wifi home-net s3cret!", "net mqtt h 1883 aqualink pw",
                             "device id well-2", "droplet prefix droplet-12CD", "pump gain 0.5", "console password longenough1",
                             "cal p1 0.5:0 4.5:100", "cal p1 clear"};
  for (const char* t : unguarded) TEST_ASSERT_TRUE_MESSAGE(parse(t).kind == Kind::Unknown, t);
}

void test_device_and_console_password() {
  auto c = parse("device id well-2 confirm");
  TEST_ASSERT_EQUAL(Kind::DeviceId, c.kind);
  TEST_ASSERT_EQUAL_STRING("well-2", c.s1);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("device id Well_2! confirm").kind);
  c = parse("console password longenough1 confirm");
  TEST_ASSERT_EQUAL(Kind::ConsolePass, c.kind);
  TEST_ASSERT_EQUAL_STRING("longenough1", c.s1);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("console password short confirm").kind);
}

void test_droplet_prefix() {
  const auto c = parse("droplet prefix droplet-12CD confirm");
  TEST_ASSERT_EQUAL(Kind::DropletPrefix, c.kind);
  TEST_ASSERT_EQUAL_STRING("droplet-12CD", c.s1);  // topics are case-sensitive
  const std::string over = "droplet prefix " + std::string(config::kDropletPrefixMax + 1, 'x') +
                           " confirm";
  for (const char* t : {"droplet prefix confirm", "droplet prefix a/b confirm",
                        "droplet prefix # confirm", "droplet prefix + confirm",
                        "droplet prefix a b confirm", over.c_str()}) {
    TEST_ASSERT_TRUE_MESSAGE(parse(t).kind == Kind::Unknown, t);
  }
}

void test_pump_gain() {
  const auto c = parse("pump gain 0.4812 confirm");
  TEST_ASSERT_EQUAL(Kind::PumpGain, c.kind);
  TEST_ASSERT_EQUAL_FLOAT(0.4812f, c.value);
  for (const char* t : {"pump gain confirm", "pump gain nan confirm", "pump gain inf confirm",
                        "pump gain 0.29 confirm", "pump gain 0.71 confirm", "pump gain 0.5x confirm",
                        "pump gain -0.5 confirm", "pump gain 0.5 0.5 confirm"}) {
    TEST_ASSERT_TRUE_MESSAGE(parse(t).kind == Kind::Unknown, t);
  }
}

void test_calibration() {
  auto c = parse("cal p2 0.5:0 2.5:50 4.5:100 confirm");
  TEST_ASSERT_EQUAL(Kind::CalSet, c.kind);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL(3, c.cal.n);
  TEST_ASSERT_EQUAL_FLOAT(2.5f, c.cal.pts[1].volts);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, c.cal.pts[2].psi);
  c = parse("cal p1 clear confirm");
  TEST_ASSERT_EQUAL(Kind::CalClear, c.kind);
  TEST_ASSERT_EQUAL(0, c.arg);
  TEST_ASSERT_EQUAL(Kind::CalShow, parse("cal show").kind);
  // Falling volts, a bad point, a bad channel, too many points.
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("cal p1 4.5:100 0.5:0 confirm").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("cal p1 0.5-0 confirm").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("cal p3 0.5:0 confirm").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown,
                    parse("cal p1 1:1 2:2 3:3 4:4 5:5 6:6 7:7 8:8 9:9 confirm").kind);
  TEST_ASSERT_EQUAL(Kind::CalSet, parse("cal p1 1:1 2:2 3:3 4:4 5:5 6:6 7:7 8:8 confirm").kind);
}

void test_log_and_quit() {
  TEST_ASSERT_EQUAL(Kind::Quit, parse("quit").kind);
  auto c = parse("log on");
  TEST_ASSERT_EQUAL(Kind::LogStream, c.kind);
  TEST_ASSERT_EQUAL(1, c.arg);
  TEST_ASSERT_EQUAL(0, parse("log off").arg);
  c = parse("log level debug");
  TEST_ASSERT_EQUAL(Kind::LogLevel, c.kind);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(log::Level::Debug), c.arg);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("log level loud").kind);
}

void test_ota_begin() {
  const std::string sig(128, 'a');
  auto c = parse(("ota begin 1048576 " + sig + " confirm").c_str());
  TEST_ASSERT_EQUAL(Kind::OtaBegin, c.kind);
  TEST_ASSERT_EQUAL_UINT32(1048576, c.size);
  TEST_ASSERT_EQUAL_HEX8(0xaa, c.sig[0]);
  TEST_ASSERT_EQUAL_HEX8(0xaa, c.sig[63]);
  TEST_ASSERT_EQUAL(Kind::OtaStatus, parse("ota status").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse(("ota begin 1048576 " + sig).c_str()).kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse(("ota begin -5 " + sig + " confirm").c_str()).kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse(("ota begin 12x " + sig + " confirm").c_str()).kind);
  TEST_ASSERT_EQUAL(Kind::Unknown,
                    parse(("ota begin 1000 " + sig.substr(2) + " confirm").c_str()).kind);
  TEST_ASSERT_EQUAL(Kind::Unknown,
                    parse(("ota begin 1000 " + std::string(127, 'a') + "g confirm").c_str()).kind);
}

void test_storage_commands() {
  TEST_ASSERT_EQUAL(Kind::EventsShow, parse("events show").kind);
  TEST_ASSERT_EQUAL_UINT32(console::kShowDefault, parse("events show").size);
  TEST_ASSERT_EQUAL_UINT32(200, parse("log show 200").size);
  TEST_ASSERT_EQUAL(Kind::LogShow, parse("log show all").kind);
  TEST_ASSERT_EQUAL_UINT32(0, parse("log show all").size);
  TEST_ASSERT_EQUAL(Kind::StorageStatus, parse("storage status").kind);
  TEST_ASSERT_EQUAL(Kind::LogStream, parse("log on").kind);
  for (const char* bad : {"events", "events show 0", "events show -5", "events show 5x",
                          "events show 5 6", "log show some", "storage", "storage erase"}) {
    TEST_ASSERT_EQUAL_MESSAGE(Kind::Unknown, parse(bad).kind, bad);
  }
}

// FW-25: features, per-alert log-only, the bench data reset and memory.
void test_feature_commands() {
  auto c = parse("feature mains on confirm");
  TEST_ASSERT_EQUAL(Kind::FeatureSet, c.kind);
  TEST_ASSERT_TRUE(c.feature == config::Feature::Mains);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(config::FeatureMode::On), c.arg);
  c = parse("alert pump_dry_run notify confirm");
  TEST_ASSERT_EQUAL(Kind::AlertSet, c.kind);
  TEST_ASSERT_TRUE(c.alert == alerts::AlertId::PumpDryRun);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(config::AlertNotify::Notify), c.arg);
  TEST_ASSERT_EQUAL(Kind::DataReset, parse("data reset confirm").kind);
  TEST_ASSERT_EQUAL(Kind::FeatureShow, parse("feature show").kind);
  TEST_ASSERT_EQUAL(Kind::AlertShow, parse("alert show").kind);
  TEST_ASSERT_EQUAL(Kind::MemoryShow, parse("memory show").kind);
  TEST_ASSERT_EQUAL(Kind::PressureShow, parse("pressure show").kind);
  TEST_ASSERT_EQUAL(Kind::DropletShow, parse("droplet show").kind);
  TEST_ASSERT_EQUAL(Kind::PumpShow, parse("pump show").kind);
  TEST_ASSERT_EQUAL(Kind::MainsShow, parse("mains show").kind);
  TEST_ASSERT_EQUAL(Kind::TemperatureShow, parse("temperature show").kind);
  TEST_ASSERT_EQUAL(Kind::LeaksShow, parse("leaks show").kind);
  TEST_ASSERT_EQUAL(Kind::CaptureShow, parse("capture show").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("pump").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("pressure").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("pressure show p1").kind);
  for (const char* bad :
       {"feature mains on", "feature valve on confirm", "feature uv off confirm",
        "feature mains auto confirm", "feature mains confirm", "alert pump_dry_run notify",
        "alert nope notify confirm", "alert pump_dry_run off confirm", "data reset",
        "data reset latches confirm", "data", "memory", "memory reset confirm"}) {
    TEST_ASSERT_EQUAL_MESSAGE(Kind::Unknown, parse(bad).kind, bad);
  }
}

// FW-26: an enable needs `confirm`, and no line switches a relay or names K1.
void test_spare_commands() {
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    const auto        s    = static_cast<config::Spare>(i);
    const std::string line = std::string("spare ") + config::wire(s);
    auto              c    = parse((line + " enable confirm").c_str());
    TEST_ASSERT_EQUAL(Kind::SpareSet, c.kind);
    TEST_ASSERT_TRUE(c.spare == s);
    TEST_ASSERT_EQUAL(1, c.arg);
    c = parse((line + " disable confirm").c_str());
    TEST_ASSERT_EQUAL(Kind::SpareSet, c.kind);
    TEST_ASSERT_EQUAL(0, c.arg);
  }
  TEST_ASSERT_EQUAL(Kind::SpareShow, parse("spare show").kind);
  for (const char* bad : {"spare relay2 enable", "spare relay1 enable confirm", "spare", "relay2 on",
                          "spare relay2 on confirm", "spare input5 enable confirm",
                          "spare relay2 confirm", "spare ac enable confirm"}) {
    TEST_ASSERT_EQUAL_MESSAGE(Kind::Unknown, parse(bad).kind, bad);
  }
}

// FW-27. No console word clears a latch, removes the panel lock or skips the test.
void test_capture_commands() {
  auto c = parse("capture start");
  TEST_ASSERT_EQUAL(Kind::CaptureStart, c.kind);
  TEST_ASSERT_EQUAL(300, c.size);  // FR-DX3
  TEST_ASSERT_EQUAL(1800, parse("capture start 1800").size);
  TEST_ASSERT_EQUAL(Kind::CaptureShow, parse("capture show").kind);
  TEST_ASSERT_EQUAL(Kind::CaptureStop, parse("capture stop").kind);
  TEST_ASSERT_EQUAL(Kind::CaptureList, parse("capture list").kind);
  c = parse("capture get 4294967295");
  TEST_ASSERT_EQUAL(Kind::CaptureGet, c.kind);
  TEST_ASSERT_EQUAL_UINT32(4294967295u, c.size);
  c = parse("capture delete 7 confirm");
  TEST_ASSERT_EQUAL(Kind::CaptureDelete, c.kind);
  TEST_ASSERT_EQUAL(7, c.size);
  c = parse("capture delete all confirm");
  TEST_ASSERT_EQUAL(Kind::CaptureDelete, c.kind);
  TEST_ASSERT_EQUAL(0, c.size);
  for (const char* bad : {"capture", "capture start 4", "capture start 1801", "capture start 60 60",
                          "capture start -60", "capture start 6x", "capture start 4294967596",
                          "capture get", "capture get 0", "capture get all", "capture get 4294967296",
                          "capture delete 7", "capture delete all", "capture delete 0 confirm",
                          "capture stop now", "capture list 1"}) {
    TEST_ASSERT_EQUAL_MESSAGE(Kind::Unknown, parse(bad).kind, bad);
  }
}

void test_commission_commands() {
  int i = 0;
  for (const char* h : {"pump", "drawdown", "decay"}) {
    const std::string s = std::string("commission ") + h;
    TEST_ASSERT_EQUAL(Kind::CommissionShow, parse(s.c_str()).kind);
    TEST_ASSERT_EQUAL(i, parse(s.c_str()).arg);
    TEST_ASSERT_EQUAL(Kind::Unknown, parse((s + " start").c_str()).kind);
    TEST_ASSERT_EQUAL(Kind::CommissionStart, parse((s + " start confirm").c_str()).kind);
    TEST_ASSERT_EQUAL(i++, parse((s + " start confirm").c_str()).arg);
  }
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("commission").kind);
  TEST_ASSERT_EQUAL(Kind::Unknown, parse("commission k").kind);
}

void test_system_command() {
  console::Command c = parse("system on");
  TEST_ASSERT_TRUE(c.kind == Kind::System);
  TEST_ASSERT_EQUAL(static_cast<int>(interlock::SystemCmd::On), c.arg);
  c = parse("system off");
  TEST_ASSERT_TRUE(c.kind == Kind::System);
  TEST_ASSERT_EQUAL(static_cast<int>(interlock::SystemCmd::Off), c.arg);
  for (const char* l : {"system", "system auto", "system on now", "system off confirm", "System on",
                        "system clear", "system hold off", "system unlock", "unlock", "panel unlock", "lock off",
                        "system off_now"}) {
    TEST_ASSERT_TRUE_MESSAGE(parse(l).kind == Kind::Unknown, l);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_capture_commands);
  RUN_TEST(test_commission_commands);
  RUN_TEST(test_system_command);
  RUN_TEST(test_basic_commands);
  RUN_TEST(test_uv_and_valve);
  RUN_TEST(test_ack_and_lamp);
  RUN_TEST(test_control_needs_confirm);
  RUN_TEST(test_reset_settings);
  RUN_TEST(test_sim_knobs);
  RUN_TEST(test_nothing_parses_as_a_clear);
  RUN_TEST(test_net_commands);
  RUN_TEST(test_guarded_commands_need_confirm);
  RUN_TEST(test_device_and_console_password);
  RUN_TEST(test_droplet_prefix);
  RUN_TEST(test_pump_gain);
  RUN_TEST(test_calibration);
  RUN_TEST(test_log_and_quit);
  RUN_TEST(test_ota_begin);
  RUN_TEST(test_storage_commands);
  RUN_TEST(test_feature_commands);
  RUN_TEST(test_spare_commands);
  return UNITY_END();
}

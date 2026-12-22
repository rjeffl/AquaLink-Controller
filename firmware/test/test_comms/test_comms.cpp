// SPDX-License-Identifier: MIT
//
// FW-07: command validation (contract §4.7), state and event payloads (§3), Discovery
// (§6), the away staleness rule (§4.3) and the publish gate (§1.4).

#include <ArduinoJson.h>
#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "comms/away.h"
#include "comms/commands.h"
#include "comms/discovery.h"
#include "comms/payloads.h"
#include "comms/publish_gate.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/interlock.h"

using namespace aqualink;
using namespace aqualink::comms;

namespace {

Inbound v(const char* topic, const char* payload) {
  static ConfigSet set;
  return validate(topic, reinterpret_cast<const uint8_t*>(payload), std::strlen(payload), false, &set);
}

Inbound cfg(const std::string& values, ConfigSet* set) {
  const std::string p = "{\"schema\":1,\"values\":{" + values + "}}";
  return validate("cmd/config", reinterpret_cast<const uint8_t*>(p.data()), p.size(), false, set);
}

using Modes = config::FeatureMode[config::kFeatureCount];
void fill(Modes& m, config::FeatureMode v) {
  for (auto& x : m) x = v;
}

using Spares = bool[config::kSpareCount];
constexpr Spares kNoSpares  = {};
constexpr Spares kAllSpares = {true, true, true, true, true, true};

controller::Snapshot base_snapshot() {
  controller::Snapshot s{};
  s.mono_s                    = 100;
  s.unix_s                    = 1800000000;
  s.started                   = true;
  s.uv.mode                   = interlock::UvMode::On;
  s.uv.state                  = interlock::UvState::Warming;
  s.uv.power                  = true;
  s.uv.ready                  = 0;
  s.uv.warmup_remaining_s     = 250;
  s.uv.pending                = interlock::Pending::None;
  s.uv.pending_s              = -1;
  s.uv.off_reason             = interlock::UvOffReason::None;
  s.valve.mode                = interlock::ValveMode::OpenRequest;
  s.valve.state               = interlock::ValveState::Closed;
  s.valve.v12                 = -1;
  s.valve.branch              = true;
  s.valve.closed_reason       = interlock::ClosedReason::UvNotReady;
  s.valve.dwell_s             = -1;
  s.valve.pending_s           = -1;
  s.restart_s                 = -1;
  s.lamp.lamp_h_tenths        = 123;
  s.lamp.lamp_d               = 4;
  s.lamp.replaced_unix_s      = 0;
  s.lamp.status               = lamp::Status::Ok;
  s.lamp.starts               = 7;
  s.pump_on                   = -1;
  s.rollup                    = alerts::Rollup::Ok;
  std::strcpy(s.rollup_reason, "OK");
  s.control_mode              = config::ControlMode::Manual;
  s.boot_reason               = controller::BootReason::PowerOn;
  s.reset = {config::UvReset::Hold, config::ValveReset::Reopen, warm::UvDid::Held,
             warm::ValveDid::Reopened, warm::Reason::None};
  s.di_levels                 = 0;
  s.di_valid                  = 0xFF;
  return s;
}

JsonDocument parse(const char* buf, size_t n) {
  JsonDocument doc;
  TEST_ASSERT_EQUAL(DeserializationError::Ok, deserializeJson(doc, buf, n).code());
  return doc;
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- §4.7 validation ----------------------------------------------------------------------

void test_bare_string_commands() {
  TEST_ASSERT_EQUAL(Action::Uv, v("cmd/uv", "on").action);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(interlock::UvCmd::Auto), v("cmd/uv", "auto").arg);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/uv", "ON").code);  // case-sensitive
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/uv", "on ").code);
  TEST_ASSERT_EQUAL(Action::Valve, v("cmd/valve", "open_request").action);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(interlock::ValveCmd::Closed),
                    v("cmd/valve", "closed").arg);
  // FR-V5: no force-open.
  TEST_ASSERT_EQUAL(Action::None, v("cmd/valve", "open").action);
  TEST_ASSERT_EQUAL(Action::None, v("cmd/valve", "force_open").action);
}

void test_size_limit_first() {
  std::string big(kCmdMaxBytes + 1, 'x');
  TEST_ASSERT_EQUAL_STRING("too_large", v("cmd/uv", big.c_str()).code);
  std::string obj = "{\"action\":\"lamp_replaced\",\"pad\":\"" + std::string(500, 'x') + "\"}";
  TEST_ASSERT_EQUAL_STRING("too_large", v("cmd/service", obj.c_str()).code);
}

void test_away() {
  auto a = v("cmd/away", "{\"state\":\"away\"}");
  TEST_ASSERT_EQUAL(Action::Away, a.action);
  TEST_ASSERT_EQUAL(1, a.arg);
  TEST_ASSERT_EQUAL(0, v("cmd/away", "{\"state\":\"home\",\"extra\":[1,2]}").arg);
  TEST_ASSERT_EQUAL_STRING("unknown_value", v("cmd/away", "{\"state\":\"vacation\"}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/away", "{\"state\":1}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/away", "{}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/away", "away").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/away", "[\"away\"]").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/away", "{\"state\":").code);
}

void test_service() {
  auto a = v("cmd/service", "{\"action\":\"ack\",\"id\":\"lamp_age\"}");
  TEST_ASSERT_EQUAL(Action::Ack, a.action);
  TEST_ASSERT_EQUAL(alerts::AlertId::LampAge, a.alert);
  TEST_ASSERT_EQUAL_STRING("unknown_value",
                           v("cmd/service", "{\"action\":\"ack\",\"id\":\"nope\"}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/service", "{\"action\":\"ack\"}").code);
  TEST_ASSERT_EQUAL(Action::AckInfoAlerts,
                    v("cmd/service", "{\"action\":\"ack_info_alerts\"}").action);
  TEST_ASSERT_EQUAL(Action::LampReplaced,
                    v("cmd/service", "{\"action\":\"lamp_replaced\"}").action);
  // Phase 2 actions are unknown until then.
  TEST_ASSERT_EQUAL_STRING("unknown_value",
                           v("cmd/service", "{\"action\":\"filter_replaced\"}").code);
  // A safety ack parses; the registry refuses it with requires_panel.
  TEST_ASSERT_EQUAL(Action::Ack, v("cmd/service", "{\"action\":\"ack\",\"id\":\"uv_fault\"}").action);
}

void test_no_command_can_clear_a_latch() {
  const char* tries[][2] = {
      {"cmd/service", "{\"action\":\"clear\"}"},
      {"cmd/service", "{\"action\":\"clear_latches\"}"},
      {"cmd/service", "{\"action\":\"panel_clear\"}"},
      {"cmd/service", "{\"action\":\"reset\",\"id\":\"uv_fault\"}"},
      {"cmd/uv", "clear"},
      {"cmd/valve", "clear"},
      {"cmd/clear", "uv_fault"},
      {"cmd/config", "{\"schema\":1,\"values\":{}}"},
  };
  for (auto& t : tries) {
    const Inbound r = v(t[0], t[1]);
    TEST_ASSERT_EQUAL_MESSAGE(Action::None, r.action, t[1]);
  }
}

void test_later_phase_topics_are_unknown() {
  TEST_ASSERT_EQUAL_STRING("unknown_value", v("cmd/hydrant", "on").code);
  // The relays that never get a topic.
  for (const char* t : {"cmd/relay1", "cmd/relay5", "cmd/valve_relay", "cmd/ac"}) {
    TEST_ASSERT_EQUAL_STRING("unknown_value", v(t, "on").code);
  }
}

// --- cmd/config (§4.6) --------------------------------------------------------------------

void test_config_parses_every_key_at_its_limits() {
  for (size_t i = 0; i < config::kKeyCount; ++i) {
    const config::KeyInfo& ki = config::info(static_cast<config::Key>(i));
    for (double x : {ki.min, ki.max}) {
      char b[96];
      if (ki.type == config::Type::Bool) {
        std::snprintf(b, sizeof b, "\"%s\":%s", ki.name, x == 1.0 ? "true" : "false");
      } else {
        std::snprintf(b, sizeof b, "\"%s\":%g", ki.name, x);
      }
      ConfigSet set;
      TEST_ASSERT_EQUAL_MESSAGE(Action::Config, cfg(b, &set).action, b);
      TEST_ASSERT_EQUAL(1, set.n);
      TEST_ASSERT_EQUAL(i, static_cast<size_t>(set.changes[0].key));
      TEST_ASSERT_TRUE_MESSAGE(set.changes[0].value == x, b);
    }
  }
}

void test_config_rejections() {
  ConfigSet set;
  Inbound   r = cfg("\"valve_dwell_s\":45,\"uv_min_on_s\":99999", &set);  // one bad key
  TEST_ASSERT_EQUAL(Action::None, r.action);
  TEST_ASSERT_EQUAL_STRING("out_of_range", r.code);
  TEST_ASSERT_EQUAL_STRING("uv_min_on_s", r.key);
  TEST_ASSERT_EQUAL_STRING("malformed", cfg("", &set).code);
  TEST_ASSERT_EQUAL_STRING("unknown_value", cfg("\"nope\":1", &set).code);
  for (const char* bad : {"\"valve_dwell_s\":\"45\"", "\"valve_dwell_s\":null",
                          "\"valve_dwell_s\":true", "\"valve_dwell_s\":45.5",
                          "\"valve_dwell_s\":[45]", "\"buzzer\":1", "\"buzzer\":\"on\""}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("malformed", cfg(bad, &set).code, bad);
  }
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/config", "{}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/config", "{\"schema\":1}").code);
  TEST_ASSERT_EQUAL_STRING("malformed",
                           v("cmd/config", "{\"values\":{\"valve_dwell_s\":45}}").code);
  TEST_ASSERT_EQUAL_STRING("malformed", v("cmd/config", "{\"schema\":1,\"values\":[1]}").code);
  // The schema comes before the values (§4.7).
  TEST_ASSERT_EQUAL_STRING("schema_mismatch",
                           v("cmd/config", "{\"schema\":2,\"values\":{\"nope\":1}}").code);
  std::string big = "{\"schema\":1,\"pad\":\"" + std::string(kConfigMaxBytes, 'x') + "\"}";
  TEST_ASSERT_EQUAL_STRING("too_large", v("cmd/config", big.c_str()).code);
}

// FR-C1, FR-C8: no local setting has a key, so none can be set over MQTT.
void test_config_has_no_key_for_a_local_setting() {
  ConfigSet set;
  for (const char* k :
       {"control_mode", "uv_reset", "valve_reset", "device_id", "pressure", "pump", "mains",
        "droplet", "temperature", "features", "feature_mains", "log_only", "uv_fault", "latch",
        "cal_p1", "mqtt_pass", "console_password", "relay2", "relay4", "input6"}) {
    for (const char* val : {"1", "\"on\"", "true"}) {
      const std::string s = std::string("\"") + k + "\":" + val;
      TEST_ASSERT_EQUAL_STRING_MESSAGE("unknown_value", cfg(s, &set).code, s.c_str());
    }
  }
}

void test_config_payload() {
  config::Config c;
  double         values[config::kKeyCount];
  for (size_t i = 0; i < config::kKeyCount; ++i) values[i] = c.get(static_cast<config::Key>(i));
  char         buf[4096];
  const size_t n = build_config(values, clock::Now{4000000000u, 1800000000}, buf, sizeof buf);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_LESS_THAN(kLargeStateMaxBytes - 200, n);  // room for later keys
  auto doc = parse(buf, n);
  TEST_ASSERT_EQUAL(config::kSchema, doc["schema"].as<int>());
  TEST_ASSERT_EQUAL(config::kKeyCount, doc["values"].size());
  TEST_ASSERT_EQUAL(30, doc["values"]["valve_dwell_s"].as<int>());
  TEST_ASSERT_TRUE(doc["values"]["buzzer"].is<bool>());
  TEST_ASSERT_TRUE(doc["values"]["pump_on_a"].isNull());  // not commissioned
  TEST_ASSERT_NOT_NULL(std::strstr(buf, "\"pump_on_a\":null"));
  TEST_ASSERT_NOT_NULL(std::strstr(buf, "\"flow_deadband_gpm\":0.05,"));
  TEST_ASSERT_NULL(std::strstr(buf, "pass"));
}

// --- payloads -----------------------------------------------------------------------------

void test_iso8601() {
  char b[24];
  TEST_ASSERT_TRUE(iso8601(1765029792, b, sizeof b));
  TEST_ASSERT_EQUAL_STRING("2025-12-06T14:03:12Z", b);
  TEST_ASSERT_TRUE(iso8601(951782400, b, sizeof b));
  TEST_ASSERT_EQUAL_STRING("2000-02-29T00:00:00Z", b);
  TEST_ASSERT_FALSE(iso8601(0, b, sizeof b));
  TEST_ASSERT_EQUAL_STRING("", b);
}

void test_uv_payload_fields_and_nulls() {
  auto   s = base_snapshot();
  char   buf[1024];
  size_t n   = build_uv(s, buf, sizeof buf, false);
  auto   doc = parse(buf, n);
  TEST_ASSERT_EQUAL_STRING("2027-01-15T08:00:00Z", doc["ts"]);
  TEST_ASSERT_EQUAL(100, doc["uptime_s"].as<int>());
  TEST_ASSERT_EQUAL_STRING("on", doc["mode"]);
  TEST_ASSERT_EQUAL_STRING("warming", doc["state"]);
  TEST_ASSERT_TRUE(doc["power"].as<bool>());
  TEST_ASSERT_TRUE(doc["ready"].is<bool>());
  TEST_ASSERT_FALSE(doc["ready"].as<bool>());
  TEST_ASSERT_EQUAL(250, doc["warmup_remaining_s"].as<int>());
  TEST_ASSERT_TRUE(doc["pending"].isNull());
  TEST_ASSERT_TRUE(doc["pending_s"].isNull());
  TEST_ASSERT_TRUE(doc["off_reason"].isNull());
  TEST_ASSERT_TRUE(doc["lamp_replaced_ts"].isNull());
  TEST_ASSERT_TRUE(std::strstr(buf, "\"lamp_h\":12.3") != nullptr);
  TEST_ASSERT_EQUAL(7, doc["lamp_starts"].as<int>());
  TEST_ASSERT_EQUAL_STRING("ok", doc["lamp_status"]);
  // Every key present, even when null (§1.2).
  for (const char* k : {"mode", "state", "power", "ready", "warmup_remaining_s", "pending",
                        "pending_s", "off_reason", "fault_latched", "sense_fault_latched",
                        "lamp_h", "lamp_d", "lamp_replaced_ts", "lamp_starts", "lamp_status"}) {
    TEST_ASSERT_TRUE_MESSAGE(doc[k].is<JsonVariantConst>() || doc[k].isNull(), k);
    TEST_ASSERT_TRUE_MESSAGE(doc.as<JsonObjectConst>()[k].isNull() ? std::strstr(buf, k) != nullptr
                                                                   : true,
                             k);
  }
}

void test_compare_body_ignores_time_and_lamp_hours() {
  auto s1 = base_snapshot();
  auto s2 = s1;
  s2.mono_s += 30;
  s2.unix_s += 30;
  s2.lamp.lamp_h_tenths += 1;
  char a[1024], b[1024];
  size_t na = build_uv(s1, a, sizeof a, true);
  size_t nb = build_uv(s2, b, sizeof b, true);
  TEST_ASSERT_EQUAL(na, nb);
  TEST_ASSERT_EQUAL_MEMORY(a, b, na);
  s2.uv.power = false;
  nb = build_uv(s2, b, sizeof b, true);
  TEST_ASSERT_FALSE(na == nb && std::memcmp(a, b, na) == 0);
}

void test_valve_and_pump_payloads() {
  auto   s = base_snapshot();
  char   buf[1024];
  size_t n   = build_valve(s, buf, sizeof buf, false);
  auto   doc = parse(buf, n);
  TEST_ASSERT_EQUAL_STRING("open_request", doc["mode"]);
  TEST_ASSERT_EQUAL_STRING("uv_not_ready", doc["closed_reason"]);
  TEST_ASSERT_TRUE(doc["v12"].isNull());
  TEST_ASSERT_TRUE(doc["dwell_s"].isNull());
  TEST_ASSERT_TRUE(doc["pending"].isNull());
  TEST_ASSERT_TRUE(doc["pending_s"].isNull());
  s.valve.pending_close = true;  // FR-V10
  s.valve.pending_s     = 42;
  n   = build_valve(s, buf, sizeof buf, false);
  doc = parse(buf, n);
  TEST_ASSERT_EQUAL_STRING("closed", doc["pending"]);
  TEST_ASSERT_EQUAL_INT(42, doc["pending_s"]);

  n   = build_pump(s, buf, sizeof buf, false);
  doc = parse(buf, n);
  TEST_ASSERT_TRUE(doc["running"].isNull());
  TEST_ASSERT_EQUAL_STRING("di4", doc["source"]);
  TEST_ASSERT_FALSE(doc["legacy_switch"].as<bool>());
}

void test_health_payload_and_size_limit() {
  auto         s = base_snapshot();
  HealthAlerts a{};
  a.count      = 12;
  for (size_t i = 0; i < a.count; ++i) {
    auto& r         = a.recs[i];
    r.id            = alerts::AlertId::LampAge;
    r.severity      = alerts::Severity::Warning;
    r.active        = true;
    r.raised_unix_s = 1800000000;
    r.last_unix_s   = 1800000000;
    r.count         = 1;
    std::memset(r.reason, 'r', alerts::kReasonCap - 1);
    r.reason[alerts::kReasonCap - 1] = '\0';
  }
  AwayView   away{1, false, 2140, -1};
  DeviceInfo dev{"0.1.0+gabc1234", 1, -61, "192.0.2.80", {141320, 118204, 90100}};
  s.features[0] = config::FeatureMode::Observe;
  char       buf[4096];
  size_t     n = build_health(s, a, away, dev, buf, sizeof buf, false);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_TRUE(n <= kLargeStateMaxBytes);
  auto doc = parse(buf, n);
  TEST_ASSERT_EQUAL(config::kFeatureCount, doc["features"].size());
  TEST_ASSERT_EQUAL_STRING("observe", doc["features"]["pressure"]);
  TEST_ASSERT_EQUAL_STRING("off", doc["features"]["mains"]);
  TEST_ASSERT_EQUAL(141320, doc["memory"]["free_b"].as<int>());
  TEST_ASSERT_EQUAL(118204, doc["memory"]["min_free_b"].as<int>());
  TEST_ASSERT_EQUAL(90100, doc["memory"]["largest_block_b"].as<int>());
  TEST_ASSERT_EQUAL(12, doc["alert_count"].as<int>());
  TEST_ASSERT_TRUE(doc["alerts"].size() < 12);  // trimmed to fit
  TEST_ASSERT_TRUE(doc["alerts"].size() >= 1);
  TEST_ASSERT_EQUAL_STRING("lamp_age", doc["alerts"][0]["id"]);
  TEST_ASSERT_EQUAL_STRING("info", doc["alerts"][0]["class"]);
  TEST_ASSERT_EQUAL_STRING("away", doc["away"]["reported"]);
  TEST_ASSERT_EQUAL_STRING("home", doc["away"]["effective"]);
  TEST_ASSERT_TRUE(doc["away"]["ha_online"].isNull());
  TEST_ASSERT_EQUAL_STRING("manual", doc["control_mode"]);
  TEST_ASSERT_EQUAL_STRING("hold", doc["reset"]["uv_reset"]);
  TEST_ASSERT_EQUAL_STRING("reopen", doc["reset"]["valve_reset"]);
  TEST_ASSERT_EQUAL_STRING("held", doc["reset"]["uv"]);
  TEST_ASSERT_EQUAL_STRING("reopened", doc["reset"]["valve"]);
  TEST_ASSERT_TRUE(doc["reset"]["reason"].isNull());
  TEST_ASSERT_EQUAL_STRING("power_on", doc["device"]["boot_reason"]);
  TEST_ASSERT_EQUAL(-61, doc["device"]["wifi_rssi"].as<int>());
  // No credential anywhere (contract §1.5).
  TEST_ASSERT_NULL(std::strstr(buf, "pass"));
}

// The heap moves all the time: the heartbeat carries it. A feature setting publishes at once.
void test_health_compare_ignores_memory_but_not_features() {
  auto         s = base_snapshot();
  HealthAlerts a{};
  AwayView     away{-1, false, -1, -1};
  DeviceInfo   d1{"v", 1, -61, "", {100, 90, 80}}, d2{"v", 1, -61, "", {1, 2, 3}};
  char         x[2048], y[2048];
  const size_t nx = build_health(s, a, away, d1, x, sizeof x, true);
  size_t       ny = build_health(s, a, away, d2, y, sizeof y, true);
  TEST_ASSERT_EQUAL(nx, ny);
  TEST_ASSERT_EQUAL_MEMORY(x, y, nx);
  s.features[2] = config::FeatureMode::On;
  ny            = build_health(s, a, away, d1, y, sizeof y, true);
  TEST_ASSERT_FALSE(nx == ny && std::memcmp(x, y, nx) == 0);
}

void test_event_payload() {
  char        buf[512];
  const char* p = "{\"action\":\"ack\",\"id\":\"uv_fault\"}";
  size_t n = build_event("cmd/service", reinterpret_cast<const uint8_t*>(p), std::strlen(p),
                         "rejected", "requires_panel", clock::Now{5, 0}, buf, sizeof buf);
  auto   doc = parse(buf, n);
  TEST_ASSERT_TRUE(doc["ts"].isNull());
  TEST_ASSERT_EQUAL_STRING("cmd/service", doc["topic"]);
  TEST_ASSERT_EQUAL_STRING(p, doc["payload"]);
  TEST_ASSERT_EQUAL_STRING("rejected", doc["result"]);
  TEST_ASSERT_EQUAL_STRING("requires_panel", doc["reason"]);
  std::string big(100, 'x');
  n   = build_event("cmd/uv", reinterpret_cast<const uint8_t*>(big.data()), big.size(), "rejected",
                    "", clock::Now{5, 0}, buf, sizeof buf);
  doc = parse(buf, n);
  TEST_ASSERT_EQUAL(64, std::strlen(doc["payload"].as<const char*>()));
  TEST_ASSERT_TRUE(doc["reason"].isNull());
}

// --- discovery ----------------------------------------------------------------------------

void test_discovery() {
  static char buf[kDiscoveryMaxBytes];
  Modes       modes;
  fill(modes, config::FeatureMode::Observe);
  size_t      n = build_discovery("aqualink", "0.1.0+gabc1234", modes, kAllSpares, buf, sizeof buf);
  char        msg[48];
  std::snprintf(msg, sizeof msg, "default ID %u bytes", static_cast<unsigned>(n));
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(n > 0);
  JsonDocument doc;
  TEST_ASSERT_EQUAL(DeserializationError::Ok, deserializeJson(doc, buf, n).code());
  TEST_ASSERT_EQUAL_STRING("aqualink_aqualink", doc["dev"]["ids"][0]);
  TEST_ASSERT_EQUAL_STRING("aqualink/aqualink/status", doc["avty_t"]);
  JsonObjectConst cmps = doc["cmps"];
  TEST_ASSERT_EQUAL(71 + 44, cmps.size());  // contract §6.2: fixed rows, config numbers

  const char* keys[] = {"health", "health_reason", "alert_count", "control_mode", "uv_enable",
                        "system", "system_phase", "interlock_test", "interlock_fault",
                        "uv_off_reason", "set_control_mode", "set_uv_reset", "set_valve_reset",
                        "set_feature_pressure", "set_feature_pump", "set_feature_mains",
                        "set_feature_droplet", "set_feature_temperature", "set_spare_relay2",
                        "set_spare_relay3", "set_spare_relay4", "set_spare_input6",
                        "set_spare_input7", "set_spare_input8", "cfg_interlock_test_s",
                        "uv_power", "uv_state", "uv_ready", "uv_fault", "uv_sense_fault",
                        "lamp_hours", "lamp_days", "lamp_replaced_at", "lamp_starts",
                        "lamp_replaced", "valve_enable", "valve_mode", "valve_open",
                        "valve_state", "valve_closed_reason", "valve_circuit_fault",
                        "valve_branch_fault", "valve_12v", "valve_branch", "pump_running",
                        "ack_info_alerts", "away_effective", "wifi_rssi", "last_command",
                        "last_outage", "heap_free", "heap_min", "heap_largest",
                        "feature_pressure", "feature_pump", "feature_mains", "feature_droplet",
                        "feature_temperature", "relay2", "relay3", "relay4", "input6",
                        "input7", "input8", "cfg_valve_dwell_s", "cfg_lp_warn_psi",
                        "p1", "p2", "dp", "dp_offset", "p1_valid", "p2_valid", "rail",
                        "low_pressure"};
  for (const char* k : keys) {
    JsonObjectConst c = cmps[k];
    TEST_ASSERT_FALSE_MESSAGE(c.isNull(), k);
    TEST_ASSERT_EQUAL_STRING_MESSAGE((std::string("aqualink_") + k).c_str(),
                                     c["uniq_id"].as<const char*>(), k);
  }
  // FR-M3: every latched-fault entity is read-only.
  // So is each sensor that reports a setting.
  for (const char* k : {"interlock_fault", "interlock_test", "system_phase", "uv_off_reason", "uv_fault", "uv_sense_fault", "valve_circuit_fault",
                        "valve_branch_fault", "health", "control_mode", "feature_pressure",
                        "feature_pump", "feature_mains", "feature_droplet",
                        "feature_temperature", "input6", "input7", "input8", "p1", "p2", "dp",
                        "dp_offset", "p1_valid", "p2_valid", "rail", "low_pressure"}) {
    TEST_ASSERT_TRUE_MESSAGE(cmps[k]["cmd_t"].isNull(), k);
  }
  // Every command a component can send is one validate() accepts, and none clears.
  for (JsonPairConst kv : cmps) {
    JsonObjectConst c = kv.value();
    if (c["cmd_t"].isNull()) continue;
    const std::string topic = c["cmd_t"].as<std::string>();
    const std::string rel   = topic.substr(std::string("aqualink/aqualink/").size());
    std::vector<std::string> payloads;
    if (!c["pl_on"].isNull()) payloads.push_back(c["pl_on"].as<std::string>());
    if (!c["pl_off"].isNull()) payloads.push_back(c["pl_off"].as<std::string>());
    if (!c["pl_prs"].isNull()) payloads.push_back(c["pl_prs"].as<std::string>());
    std::vector<std::string> values;  // a select's options, a number's two ends
    for (JsonVariantConst o : c["ops"].as<JsonArrayConst>()) values.push_back(o.as<std::string>());
    for (const char* end : {"min", "max"}) {
      if (!c[end].isNull()) values.push_back(c[end].as<std::string>());
    }
    for (const auto& value : values) {
      if (c["cmd_tpl"].isNull()) {
        payloads.push_back(value);
        continue;
      }
      const std::string tpl = c["cmd_tpl"].as<std::string>();
      const size_t      at  = tpl.find("{{ value }}");
      TEST_ASSERT_TRUE(at != std::string::npos);
      payloads.push_back(std::string(tpl).replace(at, 11, value));
    }
    TEST_ASSERT_FALSE_MESSAGE(payloads.empty(), kv.key().c_str());
    for (const auto& p : payloads) {
      TEST_ASSERT_NOT_EQUAL_MESSAGE(Action::None, v(rel.c_str(), p.c_str()).action, p.c_str());
    }
  }
  // `value_json.values` would be the dict's method in Jinja (found on the bench).
  TEST_ASSERT_EQUAL_STRING("{{ value_json['values']['valve_dwell_s'] }}",
                           cmps["cfg_valve_dwell_s"]["val_tpl"]);
  TEST_ASSERT_EQUAL_STRING("diagnostic", cmps["valve_12v"]["ent_cat"]);
  TEST_ASSERT_EQUAL_STRING("total_increasing", cmps["lamp_hours"]["stat_cla"]);
}

// FR-C8: a feature's entities are offered only while it isn't off; otherwise each is reduced
// to its platform, which removes it from HA (§6.1).
void test_discovery_follows_the_features() {
  static char buf[kDiscoveryMaxBytes];
  struct {
    config::Feature f;
    const char*     key;
  } const rows[] = {{config::Feature::Pressure, "cfg_lp_warn_psi"},
                    {config::Feature::Pump, "cfg_pump_on_a"},
                    {config::Feature::Mains, "cfg_mains_loss_delay_s"},
                    {config::Feature::Droplet, "cfg_flow_deadband_gpm"},
                    {config::Feature::Temperature, "cfg_freeze_f"}};
  for (const auto& on : rows) {
    for (config::FeatureMode m : {config::FeatureMode::Observe, config::FeatureMode::On}) {
      Modes modes;
      fill(modes, config::FeatureMode::Off);
      modes[static_cast<size_t>(on.f)] = m;
      const size_t n                   = build_discovery("aqualink", "v", modes, kNoSpares, buf, sizeof buf);
      auto         doc                 = parse(buf, n);
      for (const auto& r : rows) {
        JsonObjectConst c = doc["cmps"][r.key];
        TEST_ASSERT_EQUAL_STRING("number", c["p"]);
        TEST_ASSERT_EQUAL_MESSAGE(r.f == on.f, c.size() > 1, r.key);
      }
      for (const char* k : {"p1", "p2", "dp", "dp_offset", "p1_valid", "p2_valid", "rail",
                            "low_pressure"}) {
        TEST_ASSERT_EQUAL_MESSAGE(on.f == config::Feature::Pressure, doc["cmps"][k].size() > 1, k);
      }
      // Always offered, whatever the settings. The module is shared by three features.
      TEST_ASSERT_TRUE(doc["cmps"]["cfg_ai_frozen_s"].size() > 1);
      TEST_ASSERT_TRUE(doc["cmps"]["cfg_valve_dwell_s"].size() > 1);
      TEST_ASSERT_TRUE(doc["cmps"]["feature_mains"].size() > 1);
    }
  }
}

// FR-A9, FR-DI4: each spare's entity is offered only while it's enabled.
void test_discovery_follows_the_spares() {
  static char buf[kDiscoveryMaxBytes];
  Modes       modes;
  fill(modes, config::FeatureMode::Off);
  for (int mask = 0; mask < 64; ++mask) {
    Spares en;
    for (size_t i = 0; i < config::kSpareCount; ++i) en[i] = mask >> i & 1;
    const size_t n   = build_discovery("aqualink", "v", modes, en, buf, sizeof buf);
    auto         doc = parse(buf, n);
    for (size_t i = 0; i < config::kSpareCount; ++i) {
      const char*     key = config::wire(static_cast<config::Spare>(i));
      JsonObjectConst c   = doc["cmps"][key];
      TEST_ASSERT_EQUAL_STRING(i < 3 ? "switch" : "binary_sensor", c["p"]);
      TEST_ASSERT_EQUAL_MESSAGE(en[i], c.size() > 1, key);
      if (en[i] && i < 3) {
        TEST_ASSERT_EQUAL_STRING((std::string("aqualink/aqualink/cmd/") + key).c_str(), c["cmd_t"]);
      }
    }
  }
}

void test_spare_payload() {
  auto s               = base_snapshot();
  s.spare_enabled[0]   = true;   // relay2, off
  s.spare_enabled[2]   = true;   // relay4, on
  s.spare_enabled[3]   = true;   // input6, on
  s.spare_enabled[4]   = true;   // input7, invalid
  s.spare_relays       = 0x08;
  s.di_levels          = 0x20 | 0x80;  // input8 is on too, but disabled
  s.di_valid           = 0xFF & ~0x40;
  s.valve.relay        = true;
  char         b[kStateMaxBytes];
  const size_t n   = build_spare(s, b, sizeof b, false);
  auto         doc = parse(b, n);
  TEST_ASSERT_TRUE(doc["relay2"].is<bool>());
  TEST_ASSERT_FALSE(doc["relay2"].as<bool>());
  TEST_ASSERT_TRUE(doc["relay4"].as<bool>());
  TEST_ASSERT_TRUE(doc["input6"].as<bool>());
  for (const char* k : {"\"relay3\":null", "\"input7\":null", "\"input8\":null"}) {
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(b, k), k);
  }
  TEST_ASSERT_NOT_NULL(std::strstr(b, "\"enabled\":[\"relay2\",\"relay4\",\"input6\",\"input7\"]"));
  TEST_ASSERT_NULL(std::strstr(b, "relay1"));
  TEST_ASSERT_EQUAL(100, doc["uptime_s"].as<int>());
  // A change publishes; time alone doesn't.
  char c[kStateMaxBytes];
  build_spare(s, b, sizeof b, true);
  s.mono_s += 30;
  build_spare(s, c, sizeof c, true);
  TEST_ASSERT_EQUAL_STRING(b, c);
  s.spare_relays = 0;
  build_spare(s, c, sizeof c, true);
  TEST_ASSERT_NOT_EQUAL(0, std::strcmp(b, c));
}

void test_pressure_payload() {
  auto s                    = base_snapshot();
  auto& v                   = s.pressure;
  v.p[0]                    = {true, pressure::Fault::None, true, 52.3456f, 52.1f, 51.0f, 53.0f,
                               -0.0001f, 2.6f};
  v.p[1]                    = {false, pressure::Fault::OpenOrShortLow, false, 9, 9, 9, 9, 9, 9};
  v.dp                      = 9;
  v.rail_valid              = true;
  v.rail_v                  = 5.0314f;
  char         b[kStateMaxBytes];
  size_t       n   = build_pressure(s, b, sizeof b);
  JsonDocument doc = parse(b, n);
  TEST_ASSERT_EQUAL(100, doc["uptime_s"].as<int>());
  TEST_ASSERT_NOT_NULL(std::strstr(
      b, "\"p1\":{\"psi\":52.35,\"mean_psi\":52.1,\"min_psi\":51,\"max_psi\":53,"
         "\"slope_psi_s\":0,\"valid\":true,\"fault\":null,\"calibrated\":true}"));
  TEST_ASSERT_NOT_NULL(std::strstr(
      b, "\"p2\":{\"psi\":null,\"mean_psi\":null,\"min_psi\":null,\"max_psi\":null,"
         "\"slope_psi_s\":null,\"valid\":false,\"fault\":\"open_or_short_low\","
         "\"calibrated\":false}"));
  TEST_ASSERT_NOT_NULL(std::strstr(
      b, "\"dp_psi\":null,\"dp_mean_psi\":null,\"dp_offset_psi\":null,\"rail_v\":5.031,"
         "\"stable\":false,\"interval\":null}"));
  v.p[0].slope = NAN;  // half the window not seen yet
  n            = build_pressure(s, b, sizeof b);
  TEST_ASSERT_TRUE(parse(b, n)["p1"]["slope_psi_s"].isNull());

  // The longest payload fits §1.2.
  s.mono_s = UINT32_MAX;
  for (auto& c : v.p) {
    c = {true, pressure::Fault::OpenOrShortLow, false, -123.45f, -123.45f, -123.45f, -123.45f,
         -123.456f, 0};
  }
  v.dp_valid = v.have_offset = true;
  v.dp = v.dp_mean = v.dp_offset = -123.45f;
  n = build_pressure(s, b, sizeof b);
  char msg[48];
  std::snprintf(msg, sizeof msg, "state/pressure %u bytes", static_cast<unsigned>(n));
  TEST_MESSAGE(msg);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -123.45f, parse(b, n)["dp_offset_psi"].as<float>());
}

void test_anomaly_payload() {
  auto s = base_snapshot();
  char b[kStateMaxBytes];
  build_anomaly(s, b, sizeof b, true);
  TEST_ASSERT_EQUAL_STRING("{\"low_pressure\":null}", b);
  s.pressure.low = pressure::Low::Tripped;
  const size_t n = build_anomaly(s, b, sizeof b, false);
  TEST_ASSERT_EQUAL_STRING("tripped", parse(b, n)["low_pressure"]);
  TEST_ASSERT_EQUAL(100, parse(b, n)["uptime_s"].as<int>());
}

// §4.2a: three topics, two payloads, and nothing that names K1 or the AC relay.
void test_spare_relay_commands() {
  struct { const char* t; config::Spare s; } const ok[] = {{"cmd/relay2", config::Spare::Relay2},
                                                           {"cmd/relay3", config::Spare::Relay3},
                                                           {"cmd/relay4", config::Spare::Relay4}};
  for (const auto& o : ok) {
    for (int on = 0; on < 2; ++on) {
      const auto r = v(o.t, on ? "on" : "off");
      TEST_ASSERT_EQUAL(Action::SpareRelay, r.action);
      TEST_ASSERT_TRUE(r.spare == o.s);
      TEST_ASSERT_EQUAL(on, r.arg);
    }
    for (const char* p : {"", "ON", "on ", "auto", "toggle", "1", "true", "{\"state\":\"on\"}"}) {
      TEST_ASSERT_EQUAL_STRING_MESSAGE("malformed", v(o.t, p).code, p);
    }
  }
  for (const char* t : {"cmd/relay1", "cmd/relay0", "cmd/relay5", "cmd/relay", "cmd/relay22",
                        "cmd/relay2/", "cmd/relay2/1", "cmd/relay 2", "cmd/Relay2", "cmd/relay02",
                        "cmd/relay_ac", "cmd/ac", "cmd/input6", "relay2"}) {
    for (const char* p : {"on", "off"}) {
      TEST_ASSERT_EQUAL_MESSAGE(Action::None, v(t, p).action, t);
      TEST_ASSERT_EQUAL_STRING_MESSAGE("unknown_value", v(t, p).code, t);
    }
  }
}

// §4.2b, §4.6a: `cmd/system` and `cmd/setting`.
void test_system_and_setting_commands() {
  using config::Setting;
  TEST_ASSERT_EQUAL(Action::System, v("cmd/system", "on").action);
  TEST_ASSERT_EQUAL(static_cast<int>(interlock::SystemCmd::On), v("cmd/system", "on").arg);
  TEST_ASSERT_EQUAL(static_cast<int>(interlock::SystemCmd::Off), v("cmd/system", "off").arg);
  for (const char* p : {"", "ON", "auto", "on ", "off_now", "enable", "clear", "{}"}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("malformed", v("cmd/system", p).code, p);
  }
  auto set = [](const char* name, const char* value) {
    return v("cmd/setting", (std::string("{\"setting\":\"") + name + "\",\"value\":\"" + value +
                             "\"}").c_str());
  };
  struct { const char* n; const char* val; Setting s; int value; } const ok[] = {
      {"control_mode", "manual", Setting::ControlMode, static_cast<int>(config::ControlMode::Manual)},
      {"control_mode", "auto", Setting::ControlMode, static_cast<int>(config::ControlMode::Auto)},
      {"uv_reset", "off", Setting::UvReset, static_cast<int>(config::UvReset::Off)},
      {"uv_reset", "hold", Setting::UvReset, static_cast<int>(config::UvReset::Hold)},
      {"valve_reset", "close", Setting::ValveReset, static_cast<int>(config::ValveReset::Close)},
      {"valve_reset", "reopen", Setting::ValveReset, static_cast<int>(config::ValveReset::Reopen)},
      {"valve_reset", "hold", Setting::ValveReset, static_cast<int>(config::ValveReset::Hold)},
      {"feature.pump", "observe", Setting::Feature, static_cast<int>(config::FeatureMode::Observe)},
      {"spare.input7", "enable", Setting::Spare, 1},
      {"spare.input7", "disable", Setting::Spare, 0},
      {"alert.lamp_age", "log_only", Setting::Alert, static_cast<int>(config::AlertNotify::LogOnly)},
      {"alert.lamp_age", "default", Setting::Alert, static_cast<int>(config::AlertNotify::Default)},
      {"alert.uv_fault", "log_only", Setting::Alert, static_cast<int>(config::AlertNotify::LogOnly)}};
  for (const auto& o : ok) {
    const auto r = set(o.n, o.val);
    TEST_ASSERT_EQUAL_MESSAGE(Action::Setting, r.action, o.n);
    TEST_ASSERT_TRUE_MESSAGE(r.setting.setting == o.s, o.n);
    TEST_ASSERT_EQUAL_MESSAGE(o.value, r.setting.value, o.n);
  }
  TEST_ASSERT_TRUE(set("feature.pump", "on").setting.feature == config::Feature::Pump);
  TEST_ASSERT_TRUE(set("spare.input7", "enable").setting.spare == config::Spare::Input7);
  TEST_ASSERT_TRUE(set("alert.lamp_age", "notify").setting.alert == alerts::AlertId::LampAge);
  for (auto [n, val] : {std::pair<const char*, const char*>{"control_mode", "off"},
                        {"control_mode", "MANUAL"}, {"uv_reset", "reopen"}, {"valve_reset", "off"},
                        {"feature.valve", "on"}, {"feature.", "on"}, {"feature.pump", "enable"},
                        {"spare.relay1", "enable"}, {"spare.relay2", "on"}, {"alert.nope", "notify"},
                        {"panel_hold", "off"}, {"latch", "clear"}, {"device_id", "x"},
                        {"valve_dwell_s", "10"}, {"", ""}}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("unknown_value", set(n, val).code, n);
  }
  for (const char* p : {"", "auto", "[]", "{}", "{\"setting\":\"uv_reset\"}",
                        "{\"setting\":\"spare.relay2\",\"value\":true}",
                        "{\"setting\":3,\"value\":\"on\"}"}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("malformed", v("cmd/setting", p).code, p);
  }
}

// §4.7: before every other check, a retained one is refused. The other topics don't mind.
void test_retained_system_and_setting_are_refused() {
  static ConfigSet set;
  auto r = [&](const char* t, const std::string& p) {
    return validate(t, reinterpret_cast<const uint8_t*>(p.data()), p.size(), true, &set);
  };
  const std::string setting = "{\"setting\":\"control_mode\",\"value\":\"auto\"}";
  for (const std::string& p : {std::string("on"), std::string("off"), std::string(""), setting,
                               std::string(2000, 'x')}) {
    for (const char* t : {"cmd/system", "cmd/setting"}) {
      TEST_ASSERT_EQUAL(Action::None, r(t, p).action);
      TEST_ASSERT_EQUAL_STRING("retained", r(t, p).code);
    }
  }
  TEST_ASSERT_EQUAL(Action::Away, r("cmd/away", "{\"state\":\"away\"}").action);
}

void test_system_payload() {
  auto s = base_snapshot();
  char b[kStateMaxBytes], c[kStateMaxBytes];
  s.system.phase   = interlock::Phase::Off;
  s.system.phase_s = -1;
  build_system(s, b, sizeof b, false);
  TEST_ASSERT_NOT_NULL(std::strstr(
      b, "\"on\":false,\"phase\":\"off\",\"phase_s\":null,\"panel_hold\":null,\"planned\":false,"
         "\"interlock_test\":null}"));
  s.system = {true, interlock::Phase::Testing, 7, interlock::Hold::Valve, true,
              {interlock::TestResult::Passed, 1765000000, 1449}, false};
  build_system(s, b, sizeof b, false);
  TEST_ASSERT_NOT_NULL(std::strstr(
      b, "\"on\":true,\"phase\":\"testing\",\"phase_s\":7,\"panel_hold\":\"valve\",\"planned\":true,"
         "\"interlock_test\":{\"result\":\"passed\",\"ts\":\"2025-12-06T05:46:40Z\",\"drop_s\":1.4}}"));
  // A countdown alone doesn't publish; the phase does.
  build_system(s, b, sizeof b, true);
  s.system.phase_s = 3;
  build_system(s, c, sizeof c, true);
  TEST_ASSERT_EQUAL_STRING(b, c);
  s.system.phase = interlock::Phase::Off;
  build_system(s, c, sizeof c, true);
  TEST_ASSERT_NOT_EQUAL(0, std::strcmp(b, c));
  s.system.test = {interlock::TestResult::Failed, 0, 0};
  build_system(s, b, sizeof b, false);
  TEST_ASSERT_NOT_NULL(std::strstr(b, "{\"result\":\"failed\",\"ts\":null,\"drop_s\":null}"));
}

void test_discovery_worst_case_fits() {
  static char buf[kDiscoveryMaxBytes];
  Modes       modes;
  fill(modes, config::FeatureMode::On);
  const std::string id(config::kDeviceIdMax, 'x');
  const size_t      n = build_discovery(id.c_str(), "10.10.10+g0123456789-dirty", modes,
                                        kAllSpares, buf, sizeof buf);
  char msg[48];
  std::snprintf(msg, sizeof msg, "worst case %u bytes", static_cast<unsigned>(n));
  TEST_MESSAGE(msg);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_EQUAL(0, build_discovery(id.c_str(), "v", modes, kAllSpares, buf, 4096));  // too small: nothing
}

// --- away ---------------------------------------------------------------------------------

void test_away_staleness() {
  AwayTracker t;
  TEST_ASSERT_FALSE(t.effectiveAway(0, 1800));
  TEST_ASSERT_EQUAL(-1, t.ageS(0));
  TEST_ASSERT_TRUE(t.onAway(true, 100));
  TEST_ASSERT_FALSE(t.effectiveAway(100, 1800));  // ha_online unknown
  t.onHaStatus(true);
  TEST_ASSERT_TRUE(t.effectiveAway(100, 1800));
  TEST_ASSERT_TRUE(t.effectiveAway(1900, 1800));
  TEST_ASSERT_FALSE(t.effectiveAway(1901, 1800));  // stale
  TEST_ASSERT_FALSE(t.onAway(true, 1901));         // heartbeat
  TEST_ASSERT_TRUE(t.effectiveAway(1901, 1800));
  t.onHaStatus(false);
  TEST_ASSERT_FALSE(t.effectiveAway(1901, 1800));
  t.onConnect();
  TEST_ASSERT_EQUAL(-1, t.haOnline());
  TEST_ASSERT_TRUE(t.onAway(false, 2000));
  TEST_ASSERT_EQUAL(0, t.reported());
}

// --- gate ---------------------------------------------------------------------------------

void test_publish_gate() {
  TopicGate g;
  TEST_ASSERT_TRUE(g.due(1, 0, false));  // first
  g.sent(1, 0);
  TEST_ASSERT_FALSE(g.due(1, 100, false));
  TEST_ASSERT_FALSE(g.due(2, 499, false));  // change, but within 500 ms
  TEST_ASSERT_TRUE(g.due(2, 500, false));
  g.sent(2, 500);
  TEST_ASSERT_FALSE(g.due(2, 60499, false));
  TEST_ASSERT_TRUE(g.due(2, 60500, false));  // heartbeat
  TEST_ASSERT_TRUE(g.due(2, 600, true));     // forced
}

void test_outage_payload() {
  storage::OutageSummary o;
  o.any        = true;
  o.start_unix = 1765029792;
  o.duration_s = 1800;
  o.boots      = 1;
  o.events     = 9;
  o.first_seq  = 40;
  o.last_seq   = 49;
  o.raises[0]  = 2;
  char         b[kStateMaxBytes + 64];
  JsonDocument d;
  TEST_ASSERT_GREATER_THAN(0, build_outage(o, clock::Now{5000, 1765031592}, b, sizeof b));
  TEST_ASSERT_FALSE(deserializeJson(d, b));
  TEST_ASSERT_EQUAL(1800, d["duration_s"].as<int>());
  TEST_ASSERT_EQUAL(1, d["boots"].as<int>());
  TEST_ASSERT_EQUAL_STRING("uv_fault", d["alerts"][0]["id"]);
  TEST_ASSERT_EQUAL(2, d["alerts"][0]["raises"].as<int>());
  TEST_ASSERT_EQUAL(1, d["alerts"].size());
  // Unknown times are null, and every alert at once still fits §1.2.
  o.start_unix = 0;
  o.duration_s = -1;
  for (auto& r : o.raises) r = 65535;
  const size_t n = build_outage(o, clock::Now{5000, 0}, b, sizeof b);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_LESS_THAN(kStateMaxBytes, n);
  TEST_ASSERT_FALSE(deserializeJson(d, b));
  TEST_ASSERT_TRUE(d["duration_s"].isNull());
  TEST_ASSERT_TRUE(d["start_ts"].isNull());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_bare_string_commands);
  RUN_TEST(test_size_limit_first);
  RUN_TEST(test_away);
  RUN_TEST(test_service);
  RUN_TEST(test_no_command_can_clear_a_latch);
  RUN_TEST(test_later_phase_topics_are_unknown);
  RUN_TEST(test_config_parses_every_key_at_its_limits);
  RUN_TEST(test_config_rejections);
  RUN_TEST(test_config_has_no_key_for_a_local_setting);
  RUN_TEST(test_config_payload);
  RUN_TEST(test_iso8601);
  RUN_TEST(test_uv_payload_fields_and_nulls);
  RUN_TEST(test_compare_body_ignores_time_and_lamp_hours);
  RUN_TEST(test_valve_and_pump_payloads);
  RUN_TEST(test_health_payload_and_size_limit);
  RUN_TEST(test_health_compare_ignores_memory_but_not_features);
  RUN_TEST(test_event_payload);
  RUN_TEST(test_discovery);
  RUN_TEST(test_discovery_follows_the_features);
  RUN_TEST(test_system_and_setting_commands);
  RUN_TEST(test_retained_system_and_setting_are_refused);
  RUN_TEST(test_system_payload);
  RUN_TEST(test_discovery_worst_case_fits);
  RUN_TEST(test_discovery_follows_the_spares);
  RUN_TEST(test_spare_payload);
  RUN_TEST(test_pressure_payload);
  RUN_TEST(test_anomaly_payload);
  RUN_TEST(test_spare_relay_commands);
  RUN_TEST(test_away_staleness);
  RUN_TEST(test_publish_gate);
  RUN_TEST(test_outage_payload);
  return UNITY_END();
}

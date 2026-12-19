// SPDX-License-Identifier: MIT
//
// FW-07: command validation (contract §4.7), state and event payloads (§3), Discovery
// (§6), the away staleness rule (§4.3) and the publish gate (§1.4).

#include <ArduinoJson.h>
#include <unity.h>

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
  return validate(topic, reinterpret_cast<const uint8_t*>(payload), std::strlen(payload));
}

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
  TEST_ASSERT_EQUAL_STRING("unknown_value", v("cmd/config", "{}").code);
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
  DeviceInfo dev{"0.1.0+gabc1234", 1, -61, "192.0.2.80"};
  char       buf[2048];
  size_t     n = build_health(s, a, away, dev, buf, sizeof buf, false);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_TRUE(n <= kStateMaxBytes);
  auto doc = parse(buf, n);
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
  size_t      n = build_discovery("aqualink", "0.1.0+gabc1234", buf, sizeof buf);
  TEST_ASSERT_TRUE(n > 0);
  JsonDocument doc;
  TEST_ASSERT_EQUAL(DeserializationError::Ok, deserializeJson(doc, buf, n).code());
  TEST_ASSERT_EQUAL_STRING("aqualink_aqualink", doc["dev"]["ids"][0]);
  TEST_ASSERT_EQUAL_STRING("aqualink/aqualink/status", doc["avty_t"]);
  JsonObjectConst cmps = doc["cmps"];
  TEST_ASSERT_EQUAL(discovery_component_count(), cmps.size());
  TEST_ASSERT_EQUAL(30, cmps.size());  // contract §6.2, Phase 1A rows

  const char* keys[] = {"health", "health_reason", "alert_count", "control_mode", "uv_enable",
                        "uv_power", "uv_state", "uv_ready", "uv_fault", "uv_sense_fault",
                        "lamp_hours", "lamp_days", "lamp_replaced_at", "lamp_starts",
                        "lamp_replaced", "valve_enable", "valve_mode", "valve_open",
                        "valve_state", "valve_closed_reason", "valve_circuit_fault",
                        "valve_branch_fault", "valve_12v", "valve_branch", "pump_running",
                        "ack_info_alerts", "away_effective", "wifi_rssi", "last_command"};
  for (const char* k : keys) {
    JsonObjectConst c = cmps[k];
    TEST_ASSERT_FALSE_MESSAGE(c.isNull(), k);
    TEST_ASSERT_EQUAL_STRING_MESSAGE((std::string("aqualink_") + k).c_str(),
                                     c["uniq_id"].as<const char*>(), k);
  }
  // FR-M3: every latched-fault entity is read-only.
  for (const char* k : {"uv_fault", "uv_sense_fault", "valve_circuit_fault",
                        "valve_branch_fault", "health"}) {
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
    for (JsonVariantConst o : c["ops"].as<JsonArrayConst>()) payloads.push_back(o.as<std::string>());
    TEST_ASSERT_FALSE_MESSAGE(payloads.empty(), kv.key().c_str());
    for (const auto& p : payloads) {
      TEST_ASSERT_NOT_EQUAL_MESSAGE(Action::None, v(rel.c_str(), p.c_str()).action, p.c_str());
    }
  }
  TEST_ASSERT_EQUAL_STRING("diagnostic", cmps["valve_12v"]["ent_cat"]);
  TEST_ASSERT_EQUAL_STRING("total_increasing", cmps["lamp_hours"]["stat_cla"]);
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
  RUN_TEST(test_iso8601);
  RUN_TEST(test_uv_payload_fields_and_nulls);
  RUN_TEST(test_compare_body_ignores_time_and_lamp_hours);
  RUN_TEST(test_valve_and_pump_payloads);
  RUN_TEST(test_health_payload_and_size_limit);
  RUN_TEST(test_event_payload);
  RUN_TEST(test_discovery);
  RUN_TEST(test_away_staleness);
  RUN_TEST(test_publish_gate);
  RUN_TEST(test_outage_payload);
  return UNITY_END();
}

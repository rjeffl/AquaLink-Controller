// SPDX-License-Identifier: MIT
//
// HA device-based MQTT Discovery (contract §6). Task FW-07. Arduino-free.

#include "comms/discovery.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <string>

namespace aqualink::comms {

namespace {

enum class P : uint8_t { Sensor, Binary, Switch, Select, Button };

const char* platform(P p) {
  switch (p) {
    case P::Sensor: return "sensor";
    case P::Binary: return "binary_sensor";
    case P::Switch: return "switch";
    case P::Select: return "select";
    case P::Button: return "button";
  }
  return "sensor";
}

// A boolean field that may be null, for a binary_sensor.
#define BOOL_TPL(f) "{{ None if value_json." f " is none else ('ON' if value_json." f " else 'OFF') }}"
// A field that may be null, for a sensor.
#define VAL_TPL(f) "{{ value_json." f " }}"

struct Spec {
  const char* key;
  P           p;
  const char* name;
  const char* topic;     // state topic, relative; nullptr for a button
  const char* tpl;       // value template
  const char* dev_cla;   // nullptr: none
  const char* unit;
  const char* stat_cla;
  const char* options;   // comma-separated, for enum sensors and selects
  const char* cmd;       // command topic, relative
  const char* pl_on;     // switch payload on / button press payload
  const char* pl_off;
  bool        diag;
  const char* attr;      // json_attr_t, relative
  const char* attr_tpl;
};

// Contract §6.2, Phase 1A rows, in order.
constexpr Spec kSpecs[] = {
    {"health", P::Sensor, "Health", "state/health", VAL_TPL("rollup"), "enum", nullptr, nullptr,
     "ok,attention,fault", nullptr, nullptr, nullptr, false, "state/health",
     "{{ {'alerts': value_json.alerts} | tojson }}"},
    {"health_reason", P::Sensor, "Health reason", "state/health", VAL_TPL("reason"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"alert_count", P::Sensor, "Alert count", "state/health", VAL_TPL("alert_count"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"control_mode", P::Sensor, "Control mode", "state/health", VAL_TPL("control_mode"), "enum",
     nullptr, nullptr, "manual,auto", nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"uv_enable", P::Switch, "UV", "state/uv",
     "{{ 'ON' if value_json.mode in ['on', 'auto'] else 'OFF' }}", nullptr, nullptr, nullptr,
     nullptr, "cmd/uv", "on", "off", false, nullptr, nullptr},
    {"uv_power", P::Binary, "UV power", "state/uv", BOOL_TPL("power"), "power", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"uv_state", P::Sensor, "UV state", "state/uv", VAL_TPL("state"), "enum", nullptr, nullptr,
     "off,warming,ready,fault", nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"uv_ready", P::Binary, "UV ready", "state/uv", BOOL_TPL("ready"), nullptr, nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"uv_fault", P::Binary, "UV fault", "state/uv", BOOL_TPL("fault_latched"), "problem",
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"uv_sense_fault", P::Binary, "UV sense fault", "state/uv", BOOL_TPL("sense_fault_latched"),
     "problem", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"lamp_hours", P::Sensor, "Lamp hours", "state/uv", VAL_TPL("lamp_h"), "duration", "h",
     "total_increasing", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"lamp_days", P::Sensor, "Lamp days", "state/uv", VAL_TPL("lamp_d"), "duration", "d",
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"lamp_replaced_at", P::Sensor, "Lamp replaced", "state/uv", VAL_TPL("lamp_replaced_ts"),
     "timestamp", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"lamp_starts", P::Sensor, "Lamp starts", "state/uv", VAL_TPL("lamp_starts"), nullptr,
     nullptr, "total", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"lamp_replaced", P::Button, "Lamp replaced", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, "cmd/service", "{\"action\":\"lamp_replaced\"}", nullptr, false, nullptr, nullptr},
    {"valve_enable", P::Switch, "Valve", "state/valve",
     "{{ 'ON' if value_json.mode in ['open_request', 'auto'] else 'OFF' }}", nullptr, nullptr,
     nullptr, nullptr, "cmd/valve", "open_request", "closed", false, nullptr, nullptr},
    {"valve_mode", P::Select, "Valve mode", "state/valve",
     "{{ value_json.mode if value_json.mode in ['auto', 'closed'] else None }}", nullptr, nullptr,
     nullptr, "auto,closed", "cmd/valve", nullptr, nullptr, false, nullptr, nullptr},
    {"valve_open", P::Binary, "Valve open", "state/valve",
     "{{ 'ON' if value_json.state == 'open' else 'OFF' }}", "opening", nullptr, nullptr, nullptr,
     nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"valve_state", P::Sensor, "Valve state", "state/valve", VAL_TPL("state"), "enum", nullptr,
     nullptr, "open,closed,fault", nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"valve_closed_reason", P::Sensor, "Valve closed reason", "state/valve",
     VAL_TPL("closed_reason"), "enum", nullptr, nullptr,
     "boot,command,no_request,uv_not_ready,uv_fault,valve_fault,branch_lost,mains_loss,"
     "panel_shutdown",
     nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"valve_circuit_fault", P::Binary, "Valve circuit fault", "state/valve",
     BOOL_TPL("circuit_fault_latched"), "problem", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, false, nullptr, nullptr},
    {"valve_branch_fault", P::Binary, "Valve branch fault", "state/valve",
     BOOL_TPL("branch_fault_latched"), "problem", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, false, nullptr, nullptr},
    {"valve_12v", P::Binary, "Valve 12 V", "state/valve", BOOL_TPL("v12"), "power", nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"valve_branch", P::Binary, "Valve branch", "state/valve", BOOL_TPL("branch"), "power",
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"pump_running", P::Binary, "Pump running", "state/pump", BOOL_TPL("running"), "running",
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"ack_info_alerts", P::Button, "Acknowledge alerts", nullptr, nullptr, nullptr, nullptr,
     nullptr, nullptr, "cmd/service", "{\"action\":\"ack_info_alerts\"}", nullptr, false,
     nullptr, nullptr},
    {"away_effective", P::Sensor, "Away", "state/health", VAL_TPL("away.effective"), "enum",
     nullptr, nullptr, "home,away", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"wifi_rssi", P::Sensor, "Wi-Fi signal", "state/health", VAL_TPL("device.wifi_rssi"),
     "signal_strength", "dBm", "measurement", nullptr, nullptr, nullptr, nullptr, true, nullptr,
     nullptr},
    {"last_command", P::Sensor, "Last command", "event/command", VAL_TPL("result"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, "event/command", nullptr},
    {"last_outage", P::Sensor, "Last outage", "event/outage", VAL_TPL("duration_s"), "duration",
     "s", nullptr, nullptr, nullptr, nullptr, nullptr, true, "event/outage", nullptr},
};

void add_options(JsonObject o, const char* csv) {
  JsonArray   ops = o["ops"].to<JsonArray>();
  std::string cur;
  for (const char* p = csv;; ++p) {
    if (*p == ',' || *p == '\0') {
      ops.add(cur);
      cur.clear();
      if (*p == '\0') break;
    } else {
      cur.push_back(*p);
    }
  }
}

}  // namespace

size_t discovery_component_count() { return sizeof kSpecs / sizeof kSpecs[0]; }

size_t build_discovery(const char* device_id, const char* fw, char* out, size_t cap) {
  const std::string base = std::string("aqualink/") + device_id + "/";
  JsonDocument      doc;

  JsonObject dev = doc["dev"].to<JsonObject>();
  dev["ids"].to<JsonArray>().add(std::string("aqualink_") + device_id);
  dev["name"] = "AquaLink";
  dev["mf"]   = "M5Stack";
  dev["mdl"]  = "StamPLC + StamPLC AC";
  dev["sw"]   = fw;
  JsonObject o = doc["o"].to<JsonObject>();
  o["name"]    = "aqualink-fw";
  o["sw"]      = fw;
  doc["avty_t"] = base + "status";
  doc["qos"]    = 1;

  JsonObject cmps = doc["cmps"].to<JsonObject>();
  for (const Spec& s : kSpecs) {
    JsonObject c = cmps[s.key].to<JsonObject>();
    c["p"]       = platform(s.p);
    c["uniq_id"] = std::string(device_id) + "_" + s.key;
    c["name"]    = s.name;
    if (s.topic != nullptr) c["stat_t"] = base + s.topic;
    if (s.tpl != nullptr) c["val_tpl"] = s.tpl;
    if (s.dev_cla != nullptr) c["dev_cla"] = s.dev_cla;
    if (s.unit != nullptr) c["unit_of_meas"] = s.unit;
    if (s.stat_cla != nullptr) c["stat_cla"] = s.stat_cla;
    if (s.options != nullptr) add_options(c, s.options);
    if (s.cmd != nullptr) c["cmd_t"] = base + s.cmd;
    if (s.p == P::Switch) {
      c["pl_on"]   = s.pl_on;
      c["pl_off"]  = s.pl_off;
      c["stat_on"] = "ON";
      c["stat_off"] = "OFF";
    }
    if (s.p == P::Button) c["pl_prs"] = s.pl_on;
    if (s.diag) c["ent_cat"] = "diagnostic";
    if (s.attr != nullptr) c["json_attr_t"] = base + s.attr;
    if (s.attr_tpl != nullptr) c["json_attr_tpl"] = s.attr_tpl;
  }

  const size_t need = measureJson(doc);
  if (need + 1 > cap) return 0;
  return serializeJson(doc, out, cap);
}

}  // namespace aqualink::comms

// SPDX-License-Identifier: MIT
//
// HA device-based MQTT Discovery (contract §6). Task FW-07. Arduino-free.

#include "comms/discovery.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "logic/features.h"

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
// The same inside an object that may be null.
#define SUB_TPL(o, f) "{{ value_json." o "." f " if value_json." o " else None }}"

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
  // Offered only while this spare is enabled (FR-A9, FR-DI4). Count: always.
  config::Spare   spare   = config::Spare::Count;
  bool            cfg_cat = false;  // ent_cat: config
};

// Contract §6.2, one table per group. A new row goes in its feature's table, and an entity never
// moves to another (§6.1).
constexpr Spec kSystem[] = {
    {"health", P::Sensor, "Health", "state/health", VAL_TPL("rollup"), "enum", nullptr, nullptr,
     "ok,attention,fault", nullptr, nullptr, nullptr, false, "state/health",
     "{{ {'alerts': value_json.alerts} | tojson }}"},
    {"health_reason", P::Sensor, "Health reason", "state/health", VAL_TPL("reason"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"alert_count", P::Sensor, "Alert count", "state/health", VAL_TPL("alert_count"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"control_mode", P::Sensor, "Control mode", "state/health", VAL_TPL("control_mode"), "enum",
     nullptr, nullptr, "manual,auto", nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"system", P::Switch, "Water system", "state/system", BOOL_TPL("on"), nullptr, nullptr, nullptr,
     nullptr, "cmd/system", "on", "off", false, "state/system", nullptr},
    {"system_phase", P::Sensor, "Water system phase", "state/system", VAL_TPL("phase"), "enum",
     nullptr, nullptr,
     "off,off_wait,testing,uv_wait,uv_warming,valve_wait,valve_closed,on,mains_loss,fault",
     nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"interlock_test", P::Sensor, "Interlock test", "state/system",
     "{{ value_json.interlock_test.result if value_json.interlock_test else None }}", "enum",
     nullptr, nullptr, "passed,failed,inconclusive", nullptr, nullptr, nullptr, false,
     "state/system", "{{ (value_json.interlock_test or {}) | tojson }}"},
    {"interlock_fault", P::Binary, "Interlock fault", "state/health",
     "{{ 'ON' if value_json.alerts | selectattr('id', 'eq', 'interlock_fault') | list else 'OFF' }}",
     "problem", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"ack_info_alerts", P::Button, "Acknowledge alerts", nullptr, nullptr, nullptr, nullptr,
     nullptr, nullptr, "cmd/service", "{\"action\":\"ack_info_alerts\"}", nullptr, false,
     nullptr, nullptr},
    {"away_effective", P::Sensor, "Away", "state/health", VAL_TPL("away.effective"), "enum",
     nullptr, nullptr, "home,away", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"wifi_rssi", P::Sensor, "Wi-Fi signal", "state/health", VAL_TPL("device.wifi_rssi"),
     "signal_strength", "dBm", "measurement", nullptr, nullptr, nullptr, nullptr, true, nullptr,
     nullptr},
    {"heap_free", P::Sensor, "Heap free", "state/health", VAL_TPL("memory.free_b"), "data_size", "B",
     "measurement", nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"heap_min", P::Sensor, "Heap lowest", "state/health", VAL_TPL("memory.min_free_b"), "data_size", "B",
     "measurement", nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"heap_largest", P::Sensor, "Heap largest block", "state/health", VAL_TPL("memory.largest_block_b"), "data_size", "B",
     "measurement", nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"feature_pressure", P::Sensor, "Feature pressure", "state/health", VAL_TPL("features.pressure"),
     "enum", nullptr, nullptr, "off,observe,on", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"feature_pump", P::Sensor, "Feature pump", "state/health", VAL_TPL("features.pump"),
     "enum", nullptr, nullptr, "off,observe,on", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"feature_mains", P::Sensor, "Feature mains", "state/health", VAL_TPL("features.mains"),
     "enum", nullptr, nullptr, "off,observe,on", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"feature_droplet", P::Sensor, "Feature droplet", "state/health", VAL_TPL("features.droplet"),
     "enum", nullptr, nullptr, "off,observe,on", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"feature_temperature", P::Sensor, "Feature temperature", "state/health", VAL_TPL("features.temperature"),
     "enum", nullptr, nullptr, "off,observe,on", nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"relay2", P::Switch, "Spare relay 2", "state/spare", BOOL_TPL("relay2"), nullptr, nullptr,
     nullptr, nullptr, "cmd/relay2", "on", "off", false, nullptr, nullptr, config::Spare::Relay2},
    {"relay3", P::Switch, "Spare relay 3", "state/spare", BOOL_TPL("relay3"), nullptr, nullptr,
     nullptr, nullptr, "cmd/relay3", "on", "off", false, nullptr, nullptr, config::Spare::Relay3},
    {"relay4", P::Switch, "Spare relay 4", "state/spare", BOOL_TPL("relay4"), nullptr, nullptr,
     nullptr, nullptr, "cmd/relay4", "on", "off", false, nullptr, nullptr, config::Spare::Relay4},
    {"input6", P::Binary, "Spare input 6", "state/spare", BOOL_TPL("input6"), nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr, config::Spare::Input6},
    {"input7", P::Binary, "Spare input 7", "state/spare", BOOL_TPL("input7"), nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr, config::Spare::Input7},
    {"input8", P::Binary, "Spare input 8", "state/spare", BOOL_TPL("input8"), nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr, config::Spare::Input8},
    {"last_command", P::Sensor, "Last command", "event/command", VAL_TPL("result"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, "event/command", nullptr},
    {"last_outage", P::Sensor, "Last outage", "event/outage", VAL_TPL("duration_s"), "duration",
     "s", nullptr, nullptr, nullptr, nullptr, nullptr, true, "event/outage", nullptr},
};
constexpr Spec kWater[] = {
    {"uv_off_reason", P::Sensor, "UV off reason", "state/uv", VAL_TPL("off_reason"), "enum",
     nullptr, nullptr, "boot,command,mains_loss,panel_shutdown", nullptr, nullptr, nullptr, true,
     nullptr, nullptr},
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
     "boot,command,no_request,uv_not_ready,uv_fault,valve_fault,interlock_fault,"
     "branch_lost,mains_loss",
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
};
constexpr Spec kPressure[] = {
    {"p1", P::Sensor, "Pressure P1", "state/pressure", VAL_TPL("p1.psi"), "pressure", "psi",
     "measurement", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"p2", P::Sensor, "Pressure P2", "state/pressure", VAL_TPL("p2.psi"), "pressure", "psi",
     "measurement", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"dp", P::Sensor, "Pressure drop", "state/pressure", VAL_TPL("dp_psi"), "pressure", "psi",
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"dp_offset", P::Sensor, "Pressure drop offset", "state/pressure", VAL_TPL("dp_offset_psi"),
     "pressure", "psi", nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"p1_valid", P::Binary, "Pressure P1 valid", "state/pressure", BOOL_TPL("p1.valid"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"p2_valid", P::Binary, "Pressure P2 valid", "state/pressure", BOOL_TPL("p2.valid"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"rail", P::Sensor, "Transducer rail", "state/pressure", VAL_TPL("rail_v"), "voltage", "V",
     nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"low_pressure", P::Sensor, "Low pressure", "state/anomaly", VAL_TPL("low_pressure"), "enum",
     nullptr, nullptr, "ok,warning,alarm,tripped", nullptr, nullptr, nullptr, false, nullptr,
     nullptr},
    {"filter_replaced", P::Button, "Filter replaced", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, "cmd/service", "{\"action\":\"filter_replaced\"}", nullptr, false, nullptr, nullptr},
    {"reset_baseline_dp_offset", P::Button, "Reset pressure drop offset", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, "cmd/service",
     "{\"action\":\"reset_baseline\",\"target\":\"dp_offset\"}", nullptr, false, nullptr, nullptr,
     config::Spare::Count, true},
    {"reset_baseline_away_decay", P::Button, "Reset away decay baseline", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, "cmd/service",
     "{\"action\":\"reset_baseline\",\"target\":\"away_decay\"}", nullptr, false, nullptr,
     nullptr, config::Spare::Count, true},
};
constexpr Spec kPump[] = {
    {"pump_current", P::Sensor, "Pump current", "state/pump", VAL_TPL("current_a"), "current",
     "A", "measurement", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"ct_valid", P::Binary, "Pump CT valid", "state/pump", BOOL_TPL("ct_valid"), nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
    {"pump_cycles_today", P::Sensor, "Pump cycles today", "state/pump", VAL_TPL("cycles_today"),
     nullptr, nullptr, "total_increasing", nullptr, nullptr, nullptr, nullptr, false, nullptr,
     nullptr},
    {"pump_cycles_per_h", P::Sensor, "Pump cycles per hour", "state/pump",
     VAL_TPL("cycles_per_h"), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
     false, nullptr, nullptr},
    {"pump_run_hours", P::Sensor, "Pump run hours", "state/pump", VAL_TPL("run_h_total"),
     "duration", "h", "total_increasing", nullptr, nullptr, nullptr, nullptr, false, nullptr,
     nullptr},
    {"pump_starts", P::Sensor, "Pump starts", "state/pump", VAL_TPL("starts_total"), nullptr,
     nullptr, "total_increasing", nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"pump_duty", P::Sensor, "Pump duty", "state/pump", VAL_TPL("duty_pct"), nullptr, "%",
     nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"pump_surge_peak", P::Sensor, "Pump surge peak", "state/pump",
     SUB_TPL("last_start", "surge_peak_a"), "current", "A", "measurement", nullptr, nullptr,
     nullptr, nullptr, false, "state/pump", "{{ (value_json.last_start or {}) | tojson }}"},
    {"pump_surge_duration", P::Sensor, "Pump surge duration", "state/pump",
     SUB_TPL("last_start", "surge_ms"), "duration", "ms", "measurement", nullptr, nullptr,
     nullptr, nullptr, false, nullptr, nullptr},
    {"pump_steady_current", P::Sensor, "Pump steady current", "state/pump",
     SUB_TPL("last_cycle", "steady_a"), "current", "A", "measurement", nullptr, nullptr, nullptr,
     nullptr, false, "state/pump", "{{ (value_json.last_cycle or {}) | tojson }}"},
    {"pump_steady_deviation", P::Sensor, "Pump steady deviation", "state/pump",
     SUB_TPL("last_cycle", "steady_dev_a"), "current", "A", "measurement", nullptr, nullptr,
     nullptr, nullptr, false, nullptr, nullptr},
    {"pump_baseline", P::Sensor, "Pump baseline cycles", "state/pump",
     SUB_TPL("baseline", "cycles_learned"), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, true, "state/pump", "{{ (value_json.baseline or {}) | tojson }}"},
    {"reset_baseline_pump_start", P::Button, "Reset pump start baseline", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, "cmd/service",
     "{\"action\":\"reset_baseline\",\"target\":\"pump_start\"}", nullptr, false, nullptr,
     nullptr, config::Spare::Count, true},
    {"reset_baseline_pump_current", P::Button, "Reset pump current baseline", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, "cmd/service",
     "{\"action\":\"reset_baseline\",\"target\":\"pump_current\"}", nullptr, false, nullptr,
     nullptr, config::Spare::Count, true},
};
constexpr Spec kMains[] = {
    {"mains", P::Binary, "Mains", "state/power", BOOL_TPL("mains"), "power", nullptr, nullptr,
     nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"mains_loss_shutdown", P::Binary, "Mains-loss shutdown", "state/power",
     BOOL_TPL("mains_loss_shutdown"), "problem", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, false, nullptr, nullptr},
    {"ride_through", P::Sensor, "UPS ride-through", "state/power", VAL_TPL("last_ride_through_s"),
     "duration", "s", nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"enclosure_temp", P::Sensor, "Enclosure temperature", "state/power", VAL_TPL("enclosure_f"),
     "temperature", "°F", nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"supply_voltage", P::Sensor, "Supply voltage", "state/power", VAL_TPL("vin_v"), "voltage",
     "V", nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
};
constexpr Spec kDroplet[] = {
    {"unmetered_draw", P::Binary, "Unmetered draw", "state/anomaly", BOOL_TPL("unmetered_draw"),
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"hydrant", P::Binary, "Hydrant in use", "state/anomaly", BOOL_TPL("hydrant"), nullptr,
     nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"hydrant_on", P::Button, "Hydrant on", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
     "cmd/hydrant", "on", nullptr, false, nullptr, nullptr},
    {"hydrant_off", P::Button, "Hydrant off", nullptr, nullptr, nullptr, nullptr, nullptr,
     nullptr, "cmd/hydrant", "off", nullptr, false, nullptr, nullptr},
    {"decay_rate", P::Sensor, "Pressure decay rate", "state/anomaly", VAL_TPL("decay_psi_min"),
     nullptr, "psi/min", nullptr, nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr},
    {"droplet_fresh", P::Binary, "Droplet fresh", "state/anomaly", BOOL_TPL("droplet.fresh"),
     "connectivity", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true, nullptr, nullptr},
};
constexpr Spec kTemperature[] = {
    {"tank_temp", P::Sensor, "Tank temperature", "state/temperature", VAL_TPL("tank_f"),
     "temperature", "°F", "measurement", nullptr, nullptr, nullptr, nullptr, false, nullptr,
     nullptr},
    {"uv_chamber_temp", P::Sensor, "UV chamber temperature", "state/temperature",
     VAL_TPL("uv_chamber_f"), "temperature", "°F", "measurement", nullptr, nullptr, nullptr,
     nullptr, false, nullptr, nullptr},
    {"pipe_air_temp", P::Sensor, "Pipe air temperature", "state/temperature",
     VAL_TPL("pipe_air_f"), "temperature", "°F", "measurement", nullptr, nullptr, nullptr,
     nullptr, false, nullptr, nullptr},
};

// Entity names for the config numbers. nullptr: no entity (the booleans, §6.2). The switch has
// no default, so a new key has to be named here (-Wswitch).
const char* number_name(config::Key k) {
  using config::Key;
  switch (k) {
    case Key::UvWarmupTimeoutS:     return "UV warm-up timeout";
    case Key::UvMinOnS:             return "UV minimum on time";
    case Key::UvMinOffS:            return "UV minimum off time";
    case Key::UvSenseSettleS:       return "UV sense settle time";
    case Key::LampWarnD:            return "Lamp age warning";
    case Key::LampAlarmD:           return "Lamp age alarm";
    case Key::ValveDwellS:          return "Valve minimum closed time";
    case Key::ValveFaultDebounceS:  return "Valve fault debounce";
    case Key::AwayStaleS:           return "Away stale limit";
    case Key::PWindowS:             return "Pressure window";
    case Key::PDeadbandPsi:         return "Pressure deadband";
    case Key::PAutozeroDwellS:      return "Auto-zero dwell";
    case Key::PAutozeroStaleDwellS: return "Auto-zero dwell without Droplet";
    case Key::PAutozeroN:           return "Auto-zero samples";
    case Key::LpWarnPsi:            return "Low pressure warning";
    case Key::LpAlarmPsi:           return "Low pressure alarm";
    case Key::LpTripDebounceS:      return "Pressure switch trip debounce";
    case Key::FlowDeadbandGpm:      return "Flow deadband";
    case Key::QualifyMinGpm:        return "Filter qualifying flow";
    case Key::PumpOnA:              return "Pump on current";
    case Key::PumpOffA:             return "Pump off current";
    case Key::PumpStartWindowS:     return "Pump start window";
    case Key::SurgeEndRatio:        return "Surge end ratio";
    case Key::PumpStartMargin:      return "Pump start margin";
    case Key::PumpTrendN:           return "Pump start trend length";
    case Key::ShortCyclePerH:       return "Short-cycle rate";
    case Key::ShortCycleMinS:       return "Short-cycle duration";
    case Key::DryRunPct:            return "Dry-run current";
    case Key::MaxRunS:              return "Pump maximum run";
    case Key::OverloadRatio:        return "Overload ratio";
    case Key::CtPlausRisePsi:       return "CT check pressure rise";
    case Key::CtPlausWindowS:       return "CT check window";
    case Key::MainsAlertS:          return "Mains alert delay";
    case Key::MainsLossDelayS:      return "Mains-loss shutdown delay";
    case Key::FreezeF:              return "Freeze threshold";
    case Key::UnmeteredDebounceS:   return "Unmetered draw debounce";
    case Key::UnmeteredAlertS:      return "Unmetered draw alert delay";
    case Key::UnmeteredQuietS:      return "Unmetered draw alert delay at night";
    case Key::HydrantExpireS:       return "Hydrant toggle expiry";
    case Key::DecayRatePsiMin:      return "Pressure decay limit";
    case Key::ValveMinOpenS:        return "Valve minimum open time";
    case Key::PStableBandPsi:       return "Stable pressure band";
    case Key::PAutozeroMaxPsi:      return "Auto-zero maximum offset";
    case Key::LpHoldS:              return "Low pressure hold time";
    case Key::AiFrozenS:            return "Analog frozen limit";
    case Key::InterlockTestS:       return "Interlock test limit";
    case Key::UvChamberHighF:       return "UV chamber high temperature";
    case Key::DiagRaw:
    case Key::Buzzer:
    case Key::Count:                break;
  }
  return nullptr;
}

// The unit is the key's suffix (contract §1.3). nullptr: a ratio or a count.
const char* number_unit(const char* key) {
  static constexpr struct {
    const char* suffix;
    const char* unit;
  } kUnits[] = {{"_psi_min", "psi/min"}, {"_psi", "psi"}, {"_gpm", "gal/min"}, {"_per_h", "/h"},
                {"_pct", "%"},           {"_a", "A"},     {"_f", "\u00b0F"},   {"_d", "d"},
                {"_s", "s"}};
  const size_t n = std::strlen(key);
  for (const auto& u : kUnits) {
    const size_t m = std::strlen(u.suffix);
    if (n > m && std::strcmp(key + n - m, u.suffix) == 0) return u.unit;
  }
  return nullptr;
}

// Appends to a fixed buffer. Once something doesn't fit, nothing more is written.
class Writer {
 public:
  Writer(char* out, size_t cap) : out_(out), cap_(cap) {}
  void text(const char* s, size_t n) {
    if (!ok_ || n_ + n + 1 > cap_) {
      ok_ = false;
      return;
    }
    std::memcpy(out_ + n_, s, n);
    n_ += n;
    out_[n_] = '\0';
  }
  void text(const char* s) { text(s, std::strlen(s)); }
  void json(const JsonDocument& doc) {
    if (!ok_ || n_ + measureJson(doc) + 1 > cap_) {
      ok_ = false;
      return;
    }
    n_ += serializeJson(doc, out_ + n_, cap_ - n_);
  }
  // One member of "cmps".
  void component(const char* key, const JsonDocument& doc) {
    text(first_ ? "\"" : ",\"");
    first_ = false;
    text(key);
    text("\":");
    json(doc);
  }
  size_t size() const { return ok_ ? n_ : 0; }

 private:
  char*  out_;
  size_t cap_;
  size_t n_     = 0;
  bool   ok_    = true;
  bool   first_ = true;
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

struct Table {
  const Spec* rows;
  size_t      n;
};
template <size_t N>
constexpr Table table(const Spec (&rows)[N]) { return Table{rows, N}; }

Table rows(Group g) {
  switch (g) {
    case Group::System:      return table(kSystem);
    case Group::Water:       return table(kWater);
    case Group::Pressure:    return table(kPressure);
    case Group::Pump:        return table(kPump);
    case Group::Mains:       return table(kMains);
    case Group::Droplet:     return table(kDroplet);
    case Group::Temperature: return table(kTemperature);
    case Group::Settings:
    case Group::Count:       break;
  }
  return Table{nullptr, 0};
}

// The feature a group follows (FR-C8). Count: always offered.
config::Feature feature_of(Group g) {
  switch (g) {
    case Group::Pressure:    return config::Feature::Pressure;
    case Group::Pump:        return config::Feature::Pump;
    case Group::Mains:       return config::Feature::Mains;
    case Group::Droplet:     return config::Feature::Droplet;
    case Group::Temperature: return config::Feature::Temperature;
    case Group::System:
    case Group::Water:
    case Group::Settings:
    case Group::Count:       break;
  }
  return config::Feature::Count;
}

}  // namespace

const char* wire(Group g) {
  switch (g) {
    case Group::System:      return "system";
    case Group::Water:       return "water";
    case Group::Settings:    return "settings";
    case Group::Pressure:    return "pressure";
    case Group::Pump:        return "pump";
    case Group::Mains:       return "mains";
    case Group::Droplet:     return "droplet";
    case Group::Temperature: return "temperature";
    case Group::Count:       break;
  }
  return "";
}

bool discovery_topic(Group g, const char* device_id, char* out, size_t cap) {
  const int n = std::snprintf(out, cap, "homeassistant/device/%s/%s/config", device_id, wire(g));
  return n > 0 && static_cast<size_t>(n) < cap;
}

bool marker_topic(const char* device_id, char* out, size_t cap) {
  const int n = std::snprintf(out, cap, "homeassistant/device/%s/config", device_id);
  return n > 0 && static_cast<size_t>(n) < cap;
}

// One component at a time, so the heap holds one small document, not the whole payload.
size_t build_discovery(Group group, const char* device_id, const char* fw,
                       const config::FeatureMode* features, const bool* spares, char* out,
                       size_t cap) {
  const std::string base = std::string("aqualink/") + device_id + "/";
  Writer            w(out, cap);
  const config::Feature feature = feature_of(group);
  const bool            offered = feature == config::Feature::Count ||
                       features[static_cast<size_t>(feature)] != config::FeatureMode::Off;

  {
    JsonDocument doc;
    JsonObject   dev = doc["dev"].to<JsonObject>();
    dev["ids"].to<JsonArray>().add(std::string("aqualink_") + device_id);
    dev["name"] = "AquaLink";
    dev["mf"]   = "M5Stack";
    dev["mdl"]  = "StamPLC + StamPLC AC";
    dev["sw"]   = fw;
    JsonObject o = doc["o"].to<JsonObject>();
    o["name"]    = "aqualink-fw";
    o["sw"]      = fw;
    w.text("{\"dev\":");
    JsonDocument part;
    part.set(dev);
    w.json(part);
    w.text(",\"o\":");
    part.set(o);
    w.json(part);
    part.set(base + "status");
    w.text(",\"avty_t\":");
    w.json(part);
    w.text(",\"qos\":1,\"cmps\":{");
  }

  const Table t = rows(group);
  for (size_t i = 0; i < t.n; ++i) {
    const Spec&  s = t.rows[i];
    JsonDocument c;
    c["p"] = platform(s.p);
    if (!offered ||
        (s.spare != config::Spare::Count && !spares[static_cast<size_t>(s.spare)])) {
      w.component(s.key, c);  // the platform alone removes it (§6.1)
      continue;
    }
    c["uniq_id"] = std::string(device_id) + "_" + s.key;
    c["name"]    = s.name;
    if (s.topic != nullptr) c["stat_t"] = base + s.topic;
    if (s.tpl != nullptr) c["val_tpl"] = s.tpl;
    if (s.dev_cla != nullptr) c["dev_cla"] = s.dev_cla;
    if (s.unit != nullptr) c["unit_of_meas"] = s.unit;
    if (s.stat_cla != nullptr) c["stat_cla"] = s.stat_cla;
    if (s.options != nullptr) add_options(c.as<JsonObject>(), s.options);
    if (s.cmd != nullptr) c["cmd_t"] = base + s.cmd;
    if (s.p == P::Switch) {
      c["pl_on"]   = s.pl_on;
      c["pl_off"]  = s.pl_off;
      c["stat_on"] = "ON";
      c["stat_off"] = "OFF";
    }
    if (s.p == P::Button) c["pl_prs"] = s.pl_on;
    if (s.diag) c["ent_cat"] = "diagnostic";
    if (s.cfg_cat) c["ent_cat"] = "config";
    if (s.attr != nullptr) c["json_attr_t"] = base + s.attr;
    if (s.attr_tpl != nullptr) c["json_attr_tpl"] = s.attr_tpl;
    w.component(s.key, c);
  }

  // §4.6a: one control per operating setting, whatever the feature or spare is set to. The
  // alert.<id> settings have none.
  auto setting = [&](const std::string& key, P p, const std::string& name, const char* topic,
                     const std::string& tpl) {
    JsonDocument c;
    c["p"]       = platform(p);
    c["uniq_id"] = std::string(device_id) + "_" + key;
    c["name"]    = name;
    c["stat_t"]  = base + topic;
    c["val_tpl"] = tpl;
    c["cmd_t"]   = base + "cmd/setting";
    c["ent_cat"] = "config";
    return c;
  };
  auto choice = [&](const std::string& key, const std::string& name, const std::string& field,
                    const std::string& wire, const char* options) {
    JsonDocument c = setting(key, P::Select, name, "state/health", "{{ value_json." + field + " }}");
    c["cmd_tpl"]   = "{\"setting\":\"" + wire + "\",\"value\":\"{{ value }}\"}";
    add_options(c.as<JsonObject>(), options);
    w.component(key.c_str(), c);
  };
  if (group == Group::Settings) {
    choice("set_control_mode", "Set control mode", "control_mode", "control_mode", "manual,auto");
    choice("set_uv_reset", "UV at a reset", "reset.uv_reset", "uv_reset", "off,hold");
    choice("set_valve_reset", "Valve at a reset", "reset.valve_reset", "valve_reset",
           "close,reopen,hold");
    for (size_t i = 0; i < config::kFeatureCount; ++i) {
      const std::string n = config::wire(static_cast<config::Feature>(i));
      choice("set_feature_" + n, "Set feature " + n, "features." + n, "feature." + n,
             "off,observe,on");
    }
    for (size_t i = 0; i < config::kSpareCount; ++i) {
      const std::string n   = config::wire(static_cast<config::Spare>(i));
      const std::string key = "set_spare_" + n;
      const std::string pl  = "{\"setting\":\"spare." + n + "\",\"value\":\"";
      JsonDocument      c   = setting(key, P::Switch, "Enable " + n, "state/spare",
                                      "{{ 'ON' if '" + n + "' in value_json.enabled else 'OFF' }}");
      c["pl_on"]    = pl + "enable\"}";
      c["pl_off"]   = pl + "disable\"}";
      c["stat_on"]  = "ON";
      c["stat_off"] = "OFF";
      w.component(key.c_str(), c);
    }
  }

  // FR-M2: a number per tunable, wrapped in the §4.6 envelope, with its feature's group.
  for (size_t i = 0; i < config::kKeyCount; ++i) {
    const config::Key      k    = static_cast<config::Key>(i);
    const config::KeyInfo& ki   = config::info(k);
    const char*            name = number_name(k);
    if (name == nullptr) continue;
    config::Feature f = config::Feature::Count;
    features::key_feature(k, &f);
    if (f == config::Feature::Count ? group != Group::Settings : f != feature) continue;
    const std::string key = std::string("cfg_") + ki.name;
    JsonDocument c;
    c["p"] = "number";
    if (!offered) {
      w.component(key.c_str(), c);
      continue;
    }
    c["uniq_id"] = std::string(device_id) + "_" + key;
    c["name"]    = name;
    c["stat_t"]  = base + "state/config";
    // Subscripts: in Jinja, `value_json.values` is the dict's own method, not the field.
    c["val_tpl"] = std::string("{{ value_json['values']['") + ki.name + "'] }}";
    c["cmd_t"]   = base + "cmd/config";
    c["cmd_tpl"] = std::string("{\"schema\":") + std::to_string(config::kSchema) +
                   ",\"values\":{\"" + ki.name + "\":{{ value }} }}";
    c["min"]  = ki.min;
    c["max"]  = ki.max;
    c["step"] = ki.type == config::Type::Int ? 1 : ki.max <= 0.5 ? 0.01 : 0.1;
    c["mode"] = "box";
    if (const char* unit = number_unit(ki.name)) c["unit_of_meas"] = unit;
    c["ent_cat"] = "config";
    w.component(key.c_str(), c);
  }
  w.text("}}");
  return w.size();
}

}  // namespace aqualink::comms

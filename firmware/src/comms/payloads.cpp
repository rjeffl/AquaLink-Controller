// SPDX-License-Identifier: MIT
//
// State and event payloads (contract §3). Task FW-07. Arduino-free.

#include "comms/payloads.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "config/config.h"
#include "logic/interlock.h"
#include "logic/lamp.h"

namespace aqualink::comms {

namespace {

void stamp(JsonDocument& doc, uint32_t mono_s, int64_t unix_s) {
  char ts[24];
  if (iso8601(unix_s, ts, sizeof ts)) {
    doc["ts"] = ts;  // copied
  } else {
    doc["ts"] = nullptr;
  }
  doc["uptime_s"] = mono_s;
}

// V is a member proxy (doc["key"]), which adds the member when set.
template <typename V, typename T>
void set_or_null(V v, bool present, T value) {
  if (present) {
    v = value;
  } else {
    v = nullptr;
  }
}

template <typename V>
void enum_or_null(V v, const char* wire) {
  if (wire != nullptr && wire[0] != '\0') {
    v = wire;
  } else {
    v = nullptr;
  }
}

size_t emit(const JsonDocument& doc, char* out, size_t cap) {
  const size_t need = measureJson(doc);
  if (need + 1 > cap) return 0;
  return serializeJson(doc, out, cap);
}

// `v` in steps of 1/`per`; null if it isn't known. Adding zero turns -0 into 0.
template <typename V>
void number_or_null(V v, bool present, float value, double per) {
  if (present && std::isfinite(value)) {
    v = std::round(static_cast<double>(value) * per) / per + 0.0;
  } else {
    v = nullptr;
  }
}

void add_alert(JsonArray arr, const alerts::AlertRecord& r) {
  JsonObject o = arr.add<JsonObject>();
  const alerts::AlertInfo& info = alerts::info(r.id);
  o["id"]       = info.wire_id;
  o["class"]    = alerts::wire(info.cls);
  o["severity"] = alerts::wire(r.severity);
  o["active"]   = r.active;
  o["acked"]    = r.acked;
  o["log_only"] = r.log_only;
  char ts[24];
  if (iso8601(r.raised_unix_s, ts, sizeof ts)) o["raised_ts"] = ts; else o["raised_ts"] = nullptr;
  o["raised_uptime_s"] = r.raised_mono_s;
  if (iso8601(r.last_unix_s, ts, sizeof ts)) o["last_ts"] = ts; else o["last_ts"] = nullptr;
  o["count"]  = r.count;
  o["reason"] = r.reason;  // copied
}

}  // namespace

size_t build_uv(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  const interlock::UvView& u = s.uv;
  doc["mode"]  = interlock::wire(u.mode);
  doc["state"] = interlock::wire(u.state);
  doc["power"] = u.power;
  set_or_null(doc["ready"], u.ready >= 0, u.ready == 1);
  set_or_null(doc["warmup_remaining_s"], u.warmup_remaining_s >= 0, u.warmup_remaining_s);
  enum_or_null(doc["pending"], u.pending == interlock::Pending::On    ? "on"
                               : u.pending == interlock::Pending::Off ? "off"
                                                                      : "");
  set_or_null(doc["pending_s"], u.pending_s >= 0, u.pending_s);
  enum_or_null(doc["off_reason"], interlock::wire(u.off_reason));
  doc["fault_latched"]       = u.fault_latched;
  doc["sense_fault_latched"] = u.sense_fault_latched;
  if (!compare) {
    char h[16];
    std::snprintf(h, sizeof h, "%u.%u", static_cast<unsigned>(s.lamp.lamp_h_tenths / 10),
                  static_cast<unsigned>(s.lamp.lamp_h_tenths % 10));
    doc["lamp_h"] = serialized(std::string(h));
  }
  doc["lamp_d"] = s.lamp.lamp_d;
  char ts[24];
  if (iso8601(s.lamp.replaced_unix_s, ts, sizeof ts)) {
    doc["lamp_replaced_ts"] = ts;
  } else {
    doc["lamp_replaced_ts"] = nullptr;
  }
  doc["lamp_starts"] = s.lamp.starts;
  doc["lamp_status"] = lamp::wire(s.lamp.status);
  return emit(doc, out, cap);
}

size_t build_valve(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  const interlock::ValveView& v = s.valve;
  doc["mode"]  = interlock::wire(v.mode);
  doc["state"] = interlock::wire(v.state);
  doc["relay"] = v.relay;
  set_or_null(doc["v12"], v.v12 >= 0, v.v12 == 1);
  doc["branch"] = v.branch;
  enum_or_null(doc["closed_reason"], interlock::wire(v.closed_reason));
  set_or_null(doc["dwell_s"], v.dwell_s >= 0, v.dwell_s);
  enum_or_null(doc["pending"], v.pending_close ? "closed" : "");
  set_or_null(doc["pending_s"], v.pending_s >= 0, v.pending_s);
  doc["circuit_fault_latched"] = v.circuit_fault_latched;
  doc["branch_fault_latched"]  = v.branch_fault_latched;
  return emit(doc, out, cap);
}

size_t build_pump(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  set_or_null(doc["running"], s.pump_on >= 0, s.pump_on == 1);
  doc["source"] = "di4";
  const bool di4_valid = (s.di_valid & controller::kDiPump) != 0;
  set_or_null(doc["legacy_switch"], di4_valid, (s.di_levels & controller::kDiPump) != 0);
  return emit(doc, out, cap);
}

size_t build_system(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  const interlock::SystemView& v = s.system;
  JsonDocument                 doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  doc["on"]    = v.on;
  doc["phase"] = interlock::wire(v.phase);
  // A countdown isn't a change (§1.4).
  if (!compare) set_or_null(doc["phase_s"], v.phase_s >= 0, v.phase_s);
  enum_or_null(doc["panel_hold"], interlock::wire(v.hold));
  doc["planned"] = v.planned;
  if (v.test.result == interlock::TestResult::None) {
    doc["interlock_test"] = nullptr;
  } else {
    JsonObject t = doc["interlock_test"].to<JsonObject>();
    t["result"]  = interlock::wire(v.test.result);
    char ts[24];
    if (iso8601(v.test.unix_s, ts, sizeof ts)) {
      t["ts"] = ts;
    } else {
      t["ts"] = nullptr;
    }
    number_or_null(t["drop_s"], v.test.result == interlock::TestResult::Passed,
                   static_cast<float>(v.test.drop_ms) / 1000.0f, 10);
  }
  return emit(doc, out, cap);
}

size_t build_spare(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  JsonDocument names;
  JsonArray    enabled = names.to<JsonArray>();
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    const auto    sp    = static_cast<config::Spare>(i);
    const bool    en    = s.spare_enabled[i];
    const uint8_t relay = spare::relay_bit(sp);
    const uint8_t input = spare::input_bit(sp);
    const bool    known = en && (relay != 0 || (s.di_valid & input) != 0);
    const bool    on    = relay != 0 ? (s.spare_relays & relay) != 0 : (s.di_levels & input) != 0;
    set_or_null(doc[config::wire(sp)], known, on);
    if (en) enabled.add(config::wire(sp));
  }
  doc["enabled"] = enabled;
  return emit(doc, out, cap);
}

size_t build_pressure(const controller::Snapshot& s, char* out, size_t cap) {
  constexpr double kPsi   = 100;   // 0.01 psi
  constexpr double kMilli = 1000;  // 0.001 psi/s, 0.001 V
  const pressure::View& v = s.pressure;
  JsonDocument          doc;
  stamp(doc, s.mono_s, s.unix_s);
  static constexpr const char* kNames[config::kCalChannels] = {"p1", "p2"};
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    const pressure::Channel& c = v.p[i];
    JsonObject               o = doc[kNames[i]].to<JsonObject>();
    number_or_null(o["psi"], c.valid, c.psi, kPsi);
    number_or_null(o["mean_psi"], c.valid, c.mean, kPsi);
    number_or_null(o["min_psi"], c.valid, c.min, kPsi);
    number_or_null(o["max_psi"], c.valid, c.max, kPsi);
    number_or_null(o["slope_psi_s"], c.valid, c.slope, kMilli);
    o["valid"] = c.valid;
    enum_or_null(o["fault"], pressure::wire(c.fault));
    o["calibrated"] = c.calibrated;
  }
  number_or_null(doc["dp_psi"], v.dp_valid, v.dp, kPsi);
  number_or_null(doc["dp_mean_psi"], v.dp_valid, v.dp_mean, kPsi);
  number_or_null(doc["dp_offset_psi"], v.have_offset, v.dp_offset, kPsi);
  number_or_null(doc["rail_v"], v.rail_valid, v.rail_v, kMilli);
  doc["stable"]   = v.stable;
  doc["interval"] = nullptr;  // FW-13
  return emit(doc, out, cap);
}

size_t build_anomaly(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  enum_or_null(doc["low_pressure"], pressure::wire(s.pressure.low));
  return emit(doc, out, cap);
}

size_t build_diag_raw(const modbus::View& v, uint32_t mono_s, int64_t unix_s, char* out,
                      size_t cap) {
  JsonDocument doc;
  stamp(doc, mono_s, unix_s);
  JsonArray regs  = doc["regs"].to<JsonArray>();
  JsonArray volts = doc["volts"].to<JsonArray>();
  for (uint8_t ch = 0; ch < modbus::ws::kChannels; ++ch) {
    if (v.have) {
      regs.add(v.regs[ch]);
      volts.add(v.regs[ch] / 1000.0);
    } else {
      regs.add(nullptr);
      volts.add(nullptr);
    }
  }
  const bool rail = v.have && v.regs[2] > 0;
  set_or_null(doc["ratio_p1"], rail, rail ? static_cast<double>(v.regs[0]) / v.regs[2] : 0.0);
  set_or_null(doc["ratio_p2"], rail, rail ? static_cast<double>(v.regs[1]) / v.regs[2] : 0.0);
  uint32_t age = 0;
  for (uint8_t ch = 0; ch < 3; ++ch) {
    if (v.age_ms(ch) > age) age = v.age_ms(ch);
  }
  set_or_null(doc["sample_age_ms"], v.have, age);
  doc["modbus_errors"] = v.errors();
  return emit(doc, out, cap);
}

size_t build_health(const controller::Snapshot& s, const HealthAlerts& a, const AwayView& away,
                    const DeviceInfo& dev, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  doc["rollup"] = alerts::wire(s.rollup);
  doc["reason"] = s.rollup_reason;
  JsonArray arr = doc["alerts"].to<JsonArray>();
  doc["alert_count"]  = a.count;
  doc["control_mode"] = config::wire(s.control_mode);
  JsonObject rs = doc["reset"].to<JsonObject>();
  rs["uv_reset"]    = config::wire(s.reset.uv_reset);
  rs["valve_reset"] = config::wire(s.reset.valve_reset);
  rs["uv"]          = warm::wire(s.reset.uv);
  rs["valve"]       = warm::wire(s.reset.valve);
  enum_or_null(rs["reason"], warm::wire(s.reset.reason));
  JsonObject fs = doc["features"].to<JsonObject>();
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    fs[config::wire(static_cast<config::Feature>(i))] = config::wire(s.features[i]);
  }
  if (!compare) {
    JsonObject m = doc["memory"].to<JsonObject>();
    m["free_b"]          = dev.memory.free_b;
    m["min_free_b"]      = dev.memory.min_free_b;
    m["largest_block_b"] = dev.memory.largest_block_b;
  }
  JsonObject aw = doc["away"].to<JsonObject>();
  enum_or_null(aw["reported"], away.reported < 0 ? "" : away.reported ? "away" : "home");
  aw["effective"] = away.effective ? "away" : "home";
  if (!compare) set_or_null(aw["age_s"], away.age_s >= 0, away.age_s);
  set_or_null(aw["ha_online"], away.ha_online >= 0, away.ha_online == 1);
  JsonObject d = doc["device"].to<JsonObject>();
  d["fw"]            = dev.fw;
  d["config_schema"] = dev.config_schema;
  d["boot_reason"]   = controller::wire(s.boot_reason);
  if (!compare) set_or_null(d["wifi_rssi"], dev.wifi_rssi != INT32_MIN, dev.wifi_rssi);
  enum_or_null(d["ip"], dev.ip);

  // As many records as fit the §1.2 limit, in list order.
  const size_t limit = cap < kLargeStateMaxBytes ? cap : kLargeStateMaxBytes;
  const size_t n     = a.count < kHealthMaxAlerts ? a.count : kHealthMaxAlerts;
  for (size_t i = 0; i < n; ++i) {
    add_alert(arr, a.recs[i]);
    if (measureJson(doc) + 1 > limit) {
      arr.remove(arr.size() - 1);
      break;
    }
  }
  return emit(doc, out, limit);
}

size_t build_config(const double* values, clock::Now now, char* out, size_t cap) {
  JsonDocument doc;
  stamp(doc, now.mono_s, now.unix_s);
  doc["schema"] = config::kSchema;
  JsonObject o  = doc["values"].to<JsonObject>();
  for (size_t i = 0; i < config::kKeyCount; ++i) {
    const config::KeyInfo& ki = config::info(static_cast<config::Key>(i));
    if (ki.type == config::Type::Bool) {
      o[ki.name] = values[i] == 1.0;
    } else {
      set_or_null(o[ki.name], !std::isnan(values[i]), values[i]);
    }
  }
  return emit(doc, out, cap < kLargeStateMaxBytes ? cap : kLargeStateMaxBytes);
}

size_t build_event(const char* rel_topic, const uint8_t* payload, size_t len, const char* result,
                   const char* reason, clock::Now now, char* out, size_t cap) {
  JsonDocument doc;
  stamp(doc, now.mono_s, now.unix_s);
  doc["topic"] = rel_topic;
  char p[65];
  const size_t n = len < 64 ? len : 64;
  std::memcpy(p, payload, n);
  p[n] = '\0';
  doc["payload"] = p;
  doc["result"]  = result;
  enum_or_null(doc["reason"], reason);
  return emit(doc, out, cap);
}

size_t build_outage(const storage::OutageSummary& o, clock::Now now, char* out, size_t cap) {
  JsonDocument doc;
  stamp(doc, now.mono_s, now.unix_s);
  char ts[24];
  if (iso8601(o.start_unix, ts, sizeof ts)) doc["start_ts"] = ts; else doc["start_ts"] = nullptr;
  set_or_null(doc["duration_s"], o.duration_s >= 0, o.duration_s);
  doc["boots"]     = o.boots;
  doc["events"]    = o.events;
  doc["first_seq"] = o.first_seq;
  doc["last_seq"]  = o.last_seq;
  doc["truncated"] = o.truncated;
  JsonArray    arr   = doc["alerts"].to<JsonArray>();
  const size_t limit = cap < kStateMaxBytes ? cap : kStateMaxBytes;
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    if (o.raises[i] == 0) continue;
    JsonObject a = arr.add<JsonObject>();
    a["id"]      = alerts::info(static_cast<alerts::AlertId>(i)).wire_id;
    a["raises"]  = o.raises[i];
    if (measureJson(doc) + 1 > limit) {
      arr.remove(arr.size() - 1);
      break;
    }
  }
  return emit(doc, out, limit);
}

}  // namespace aqualink::comms

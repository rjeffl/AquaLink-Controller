// SPDX-License-Identifier: MIT
//
// State and event payloads (contract §3). Task FW-07. Arduino-free.

#include "comms/payloads.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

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

// 1, 0, or -1 for null.
template <typename V>
void tri_or_null(V v, int8_t value) {
  if (value >= 0) {
    v = value == 1;
  } else {
    v = nullptr;
  }
}

// Negative: null.
template <typename V>
void count_or_null(V v, int32_t value) {
  if (value >= 0) {
    v = value;
  } else {
    v = nullptr;
  }
}

template <typename V>
void time_or_null(V v, int64_t unix_s) {
  char ts[24];
  if (iso8601(unix_s, ts, sizeof ts)) {
    v = ts;  // copied
  } else {
    v = nullptr;
  }
}

// §3.4's phase 2 fields.
void add_pump_metrics(JsonDocument& doc, const pump::View& v, bool compare) {
  number_or_null(doc["current_a"], true, v.current_a, compare ? 5 : 100);  // deadband 0.2 A
  tri_or_null(doc["ct_valid"], v.ct_valid);
  count_or_null(doc["cycles_today"], v.cycles_today);
  number_or_null(doc["cycles_per_h"], true, v.cycles_per_h, 10);
  if (!compare) {
    if (std::isnan(v.run_h_total)) {
      doc["run_h_total"] = nullptr;
    } else {
      doc["run_h_total"] = std::round(v.run_h_total * 100) / 100;
    }
  }
  count_or_null(doc["starts_total"], v.starts_total);
  count_or_null(doc["mean_cycle_s"], v.mean_cycle_s);
  if (!compare) number_or_null(doc["duty_pct"], true, v.duty_pct, 10);
  if (v.last_start.have) {
    JsonObject o = doc["last_start"].to<JsonObject>();
    number_or_null(o["surge_peak_a"], true, v.last_start.surge_peak_a, 100);
    o["surge_peak_clipped"] = v.last_start.surge_peak_clipped;
    count_or_null(o["surge_ms"], v.last_start.surge_ms);
    count_or_null(o["surges"], v.last_start.surges);
  } else {
    doc["last_start"] = nullptr;
  }
  if (v.last_cycle.have) {
    const pump::Cycle& c = v.last_cycle;
    JsonObject         o = doc["last_cycle"].to<JsonObject>();
    time_or_null(o["start_ts"], c.start_unix_s);
    count_or_null(o["run_s"], c.run_s);
    number_or_null(o["steady_a"], true, c.steady_a, 100);
    number_or_null(o["steady_dev_a"], true, c.steady_dev_a, 1000);
    number_or_null(o["steady_max_a"], true, c.steady_max_a, 100);
    number_or_null(o["p1_start_psi"], true, c.p1_start_psi, 100);
    number_or_null(o["p1_end_psi"], true, c.p1_end_psi, 100);
    number_or_null(o["rise_psi_s"], true, c.rise_psi_s, 1000);
  } else {
    doc["last_cycle"] = nullptr;
  }
  if (v.baseline.cycles_learned >= 0) {
    JsonObject o = doc["baseline"].to<JsonObject>();
    number_or_null(o["surge_peak_a"], true, v.baseline.surge_peak_a, 100);
    count_or_null(o["surge_ms"], v.baseline.surge_ms);
    number_or_null(o["steady_a"], true, v.baseline.steady_a, 100);
    number_or_null(o["steady_dev_a"], true, v.baseline.steady_dev_a, 1000);
    o["cycles_learned"] = v.baseline.cycles_learned;
  } else {
    doc["baseline"] = nullptr;
  }
  doc["ext"].to<JsonObject>();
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
  // What `running` comes from: the CT only at `on` (Controller::pumpOn()).
  const bool ct = s.pump.source == pump::Source::Ct &&
                  s.features[static_cast<size_t>(config::Feature::Pump)] == config::FeatureMode::On;
  doc["source"] = pump::wire(ct ? pump::Source::Ct : pump::Source::Di4);
  const bool di4_valid = (s.di_valid & controller::kDiPump) != 0;
  set_or_null(doc["legacy_switch"], di4_valid, (s.di_levels & controller::kDiPump) != 0);
  if (s.features[static_cast<size_t>(config::Feature::Pump)] != config::FeatureMode::Off) {
    add_pump_metrics(doc, s.pump, compare);
  }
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
  doc["locked"]  = v.locked;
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
  const droplet::Interval& iv = s.droplet.interval;
  if (iv.seq != 0) {
    JsonObject o = doc["interval"].to<JsonObject>();
    o["seq"]     = iv.seq;
    time_or_null(o["end_ts"], iv.end_unix_s);
    number_or_null(o["dur_s"], true, iv.dur_s, 10);
    number_or_null(o["flow_gpm"], true, iv.flow_gpm, 1000);
    number_or_null(o["dp_mean_psi"], true, iv.dp_mean_psi, kPsi);
    o["qualifying"] = iv.qualifying;
  } else {
    doc["interval"] = nullptr;
  }
  return emit(doc, out, cap);
}

size_t build_anomaly(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  enum_or_null(doc["low_pressure"], pressure::wire(s.pressure.low));
  const leaks::View& l = s.leaks;
  tri_or_null(doc["unmetered_draw"], l.unmetered_draw);
  if (!compare) count_or_null(doc["unmetered_draw_s"], l.unmetered_draw_s);
  tri_or_null(doc["hydrant"], l.hydrant);
  if (!compare) count_or_null(doc["hydrant_expires_s"], l.hydrant_expires_s);
  number_or_null(doc["decay_psi_min"], true, l.decay_psi_min, compare ? 10 : 1000);
  if (l.away.have) {
    JsonObject o = doc["away_decay"].to<JsonObject>();
    time_or_null(o["start_ts"], l.away.start_unix_s);
    count_or_null(o["dur_s"], l.away.dur_s);
    number_or_null(o["drop_psi"], true, l.away.drop_psi, 100);
    number_or_null(o["rate_psi_min"], true, l.away.rate_psi_min, 1000);
    number_or_null(o["baseline_psi_min"], true, l.away.baseline_psi_min, 1000);
    tri_or_null(o["exceeded"], l.away.exceeded);
  } else {
    doc["away_decay"] = nullptr;
  }
  const droplet::View& d = s.droplet;
  JsonObject           o = doc["droplet"].to<JsonObject>();
  tri_or_null(o["fresh"], d.fresh);
  if (!compare) {
    count_or_null(o["state_age_s"], d.state_age_s);
    count_or_null(o["health_age_s"], d.health_age_s);
  }
  number_or_null(o["flow_gpm"], true, d.flow_gpm, 1000);
  return emit(doc, out, cap);
}

size_t build_power(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  const power::View& v = s.power;
  JsonDocument       doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  tri_or_null(doc["mains"], v.mains);
  if (!compare) count_or_null(doc["mains_absent_s"], v.mains_absent_s);
  tri_or_null(doc["mains_loss_shutdown"], v.mains_loss_shutdown);
  count_or_null(doc["last_ride_through_s"], v.last_ride_through_s);
  enum_or_null(doc["last_ride_through_end"], power::wire(v.last_ride_through_end));
  count_or_null(doc["ride_throughs"], v.ride_throughs);
  number_or_null(doc["enclosure_f"], true, v.enclosure_f, compare ? 1 : 10);
  number_or_null(doc["vin_v"], true, v.vin_v, compare ? 5 : 100);
  return emit(doc, out, cap);
}

size_t build_temperature(const controller::Snapshot& s, char* out, size_t cap, bool compare) {
  JsonDocument doc;
  if (!compare) stamp(doc, s.mono_s, s.unix_s);
  JsonDocument faults;
  for (size_t i = 0; i < temperature::kProbes; ++i) {
    const temperature::Reading& r    = s.temperature.p[i];
    const std::string           name = temperature::wire(static_cast<temperature::Probe>(i));
    number_or_null(doc[name + "_f"], r.fault == temperature::Fault::None, r.f,
                   compare ? 2 : 10);  // deadband 0.5 °F
    enum_or_null(faults[name], temperature::wire(r.fault));
  }
  doc["faults"] = faults;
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

// SPDX-License-Identifier: MIT
//
// Runtime configuration (FR-C1; contract §4.6). Task FW-02. Arduino-free.

#include "config/config.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace aqualink::config {
namespace {

constexpr double kUnset = NAN;

using T = Type;

// Contract §4.6, frozen v1 ranges (revision 3). Indexed by Key. store_id never changes.
// name, store_id, type, has_default, default, min, max, persisted, phase
const KeyInfo kKeys[kKeyCount] = {
    {"uv_warmup_timeout_s", 1, T::Int, true, 300, 60, 900, true, 1},
    {"uv_min_on_s", 2, T::Int, true, 900, 0, 3600, true, 1},
    {"uv_min_off_s", 3, T::Int, true, 300, 60, 3600, true, 1},
    {"uv_sense_settle_s", 4, T::Int, true, 5, 2, 60, true, 1},
    {"lamp_warn_d", 5, T::Int, true, 335, 30, 730, true, 1},
    {"lamp_alarm_d", 6, T::Int, true, 365, 30, 730, true, 1},
    {"valve_dwell_s", 7, T::Int, true, 30, 10, 600, true, 1},
    {"valve_fault_debounce_s", 8, T::Int, true, 5, 2, 30, true, 1},
    {"away_stale_s", 9, T::Int, true, 1800, 900, 7200, true, 1},
    {"p_window_s", 10, T::Int, true, 10, 2, 60, true, 1},
    {"p_deadband_psi", 11, T::Real, true, 0.5, 0.1, 5, true, 1},
    {"p_autozero_dwell_s", 12, T::Int, true, 60, 30, 600, true, 1},
    {"p_autozero_stale_dwell_s", 13, T::Int, true, 180, 60, 1800, true, 1},
    {"p_autozero_n", 14, T::Int, true, 20, 5, 100, true, 1},
    {"lp_warn_psi", 15, T::Real, true, 15, 11, 30, true, 1},
    {"lp_alarm_psi", 16, T::Real, true, 12, 10, 25, true, 1},
    {"lp_trip_debounce_s", 17, T::Int, true, 60, 10, 600, true, 1},
    {"diag_raw", 18, T::Bool, true, 0, 0, 1, false, 1},
    {"flow_deadband_gpm", 19, T::Real, true, 0.05, 0.01, 0.5, true, 2},
    {"qualify_min_gpm", 20, T::Real, true, 1.0, 0.2, 5, true, 2},
    {"pump_on_a", 21, T::Real, false, kUnset, 0.5, 20, true, 2},
    {"pump_off_a", 22, T::Real, false, kUnset, 0.5, 20, true, 2},
    {"pump_start_window_s", 23, T::Int, true, 2, 1, 5, true, 2},
    {"surge_end_ratio", 24, T::Real, true, 1.5, 1.1, 3, true, 2},
    {"pump_start_margin", 25, T::Real, true, 2.0, 1.2, 5, true, 2},
    {"short_cycle_per_h", 26, T::Int, true, 10, 2, 60, true, 2},
    {"short_cycle_min_s", 27, T::Int, true, 30, 5, 300, true, 2},
    {"dry_run_pct", 28, T::Int, true, 60, 20, 95, true, 2},
    {"max_run_s", 29, T::Int, true, 900, 120, 3600, true, 2},
    {"overload_ratio", 30, T::Real, true, 1.4, 1.1, 3, true, 2},
    {"ct_plaus_rise_psi", 31, T::Real, true, 15, 5, 40, true, 2},
    {"ct_plaus_window_s", 32, T::Int, true, 300, 60, 1800, true, 2},
    {"mains_alert_s", 33, T::Int, true, 45, 20, 300, true, 2},
    {"mains_loss_delay_s", 34, T::Int, true, 45, 20, 300, true, 2},
    {"freeze_f", 35, T::Int, true, 40, 32, 60, true, 2},
    {"unmetered_debounce_s", 36, T::Int, true, 15, 10, 120, true, 2},
    {"unmetered_alert_s", 37, T::Int, true, 1200, 300, 7200, true, 2},
    {"hydrant_expire_s", 38, T::Int, true, 14400, 900, 43200, true, 2},
    {"decay_rate_psi_min", 39, T::Real, false, kUnset, 0.1, 10, true, 2},
    {"buzzer", 40, T::Bool, true, 0, 0, 1, true, 1},
    {"valve_min_open_s", 41, T::Int, true, 60, 60, 600, true, 1},
    {"p_stable_band_psi", 42, T::Real, true, 0.5, 0.2, 3, true, 1},
    {"p_autozero_max_psi", 43, T::Real, true, 5, 1, 10, true, 1},
    {"lp_hold_s", 44, T::Int, true, 1, 1, 30, true, 1},
    {"ai_frozen_s", 45, T::Int, true, 10, 5, 300, true, 1},
    {"interlock_test_s", 46, T::Int, true, 10, 2, 10, true, 1},  // D38: 10 is the approved maximum
    {"uv_chamber_high_f", 47, T::Int, false, kUnset, 70, 160, true, 2},  // FR-T4: unset, no alert
    {"pump_trend_n", 48, T::Int, true, 10, 5, 20, true, 2},  // to diagnostics::kTrendMax
    {"unmetered_quiet_s", 49, T::Int, true, 300, 60, 1800, true, 2},
};

constexpr char kDefaultDeviceId[] = "aqualink";

double v(const double* values, Key k) { return values[static_cast<size_t>(k)]; }

// A rule holds if either side is unset (commissioning keys).
bool gt(double a, double b) { return std::isnan(a) || std::isnan(b) || a > b; }
bool ge(double a, double b) { return std::isnan(a) || std::isnan(b) || a >= b; }

}  // namespace

const KeyInfo& info(Key key) {
  size_t i = static_cast<size_t>(key);
  return kKeys[i < kKeyCount ? i : 0];
}

bool parse_key(const char* name, Key* out) {
  if (!name) return false;
  for (size_t i = 0; i < kKeyCount; ++i) {
    if (std::strcmp(kKeys[i].name, name) == 0) {
      *out = static_cast<Key>(i);
      return true;
    }
  }
  return false;
}

bool key_for_store_id(uint8_t store_id, Key* out) {
  for (size_t i = 0; i < kKeyCount; ++i) {
    if (kKeys[i].store_id == store_id) {
      *out = static_cast<Key>(i);
      return true;
    }
  }
  return false;
}

const char* wire(SetError e) {
  switch (e) {
    case SetError::Ok: return "ok";
    case SetError::WrongType: return "malformed";
    default: return "out_of_range";
  }
}

const char* wire(ControlMode m) { return m == ControlMode::Auto ? "auto" : "manual"; }
const char* wire(UvReset v) { return v == UvReset::Hold ? "hold" : "off"; }
const char* wire(ValveReset v) {
  switch (v) {
    case ValveReset::Reopen: return "reopen";
    case ValveReset::Hold: return "hold";
    default: return "close";
  }
}

const char* wire(Feature f) {
  switch (f) {
    case Feature::Pressure:    return "pressure";
    case Feature::Pump:        return "pump";
    case Feature::Mains:       return "mains";
    case Feature::Droplet:     return "droplet";
    case Feature::Temperature: return "temperature";
    case Feature::Count:       break;
  }
  return "";
}

const char* wire(FeatureMode m) {
  switch (m) {
    case FeatureMode::Observe: return "observe";
    case FeatureMode::On:      return "on";
    default:                   return "off";
  }
}

const char* wire(AlertNotify n) {
  switch (n) {
    case AlertNotify::LogOnly: return "log_only";
    case AlertNotify::Notify:  return "notify";
    default:                   return "default";
  }
}

bool parse_feature(const char* name, Feature* out) {
  for (size_t i = 0; name != nullptr && i < kFeatureCount; ++i) {
    if (std::strcmp(wire(static_cast<Feature>(i)), name) == 0) {
      *out = static_cast<Feature>(i);
      return true;
    }
  }
  return false;
}

bool parse_feature_mode(const char* name, FeatureMode* out) {
  for (FeatureMode m : {FeatureMode::Off, FeatureMode::Observe, FeatureMode::On}) {
    if (name != nullptr && std::strcmp(wire(m), name) == 0) {
      *out = m;
      return true;
    }
  }
  return false;
}

const char* wire(Spare s) {
  switch (s) {
    case Spare::Relay2: return "relay2";
    case Spare::Relay3: return "relay3";
    case Spare::Relay4: return "relay4";
    case Spare::Input6: return "input6";
    case Spare::Input7: return "input7";
    case Spare::Input8: return "input8";
    case Spare::Count:  break;
  }
  return "";
}

bool parse_spare(const char* name, Spare* out) {
  for (size_t i = 0; name != nullptr && i < kSpareCount; ++i) {
    if (std::strcmp(wire(static_cast<Spare>(i)), name) == 0) {
      *out = static_cast<Spare>(i);
      return true;
    }
  }
  return false;
}

SetError check(Key key, double value) {
  if (static_cast<size_t>(key) >= kKeyCount || !std::isfinite(value)) return SetError::WrongType;
  const KeyInfo& ki = info(key);
  switch (ki.type) {
    case Type::Bool:
      if (value != 0.0 && value != 1.0) return SetError::WrongType;
      break;
    case Type::Int:
      if (std::floor(value) != value) return SetError::WrongType;
      break;
    case Type::Real: break;
  }
  if (value < ki.min || value > ki.max) return SetError::OutOfRange;
  return SetError::Ok;
}

bool valid_device_id(const char* id) {
  if (!id) return false;
  size_t n = 0;
  for (; id[n]; ++n) {
    char c = id[n];
    bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok || n >= kDeviceIdMax) return false;
  }
  return n >= 1;
}

bool valid_droplet_prefix(const char* p) {
  if (!p) return false;
  size_t n = 0;
  for (; p[n]; ++n) {
    const char c  = p[n];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-';
    if (!ok || n >= kDropletPrefixMax) return false;
  }
  return n >= 1;
}

bool valid_ct_gain(float v_per_a) { return v_per_a >= kCtGainMin && v_per_a <= kCtGainMax; }

bool valid_cal(const ChannelCal& cal) {
  if (cal.n > kCalMaxPoints) return false;
  for (size_t i = 0; i < cal.n; ++i) {
    if (!std::isfinite(cal.pts[i].volts) || !std::isfinite(cal.pts[i].psi)) return false;
    if (i > 0 && !(cal.pts[i].volts > cal.pts[i - 1].volts && cal.pts[i].psi > cal.pts[i - 1].psi)) {
      return false;
    }
  }
  return true;
}

namespace {
bool printable_word(const char* s, size_t cap, bool allow_empty) {
  size_t n = 0;
  for (; s[n] != '\0'; ++n) {
    if (n >= cap) return false;
    const char c = s[n];
    if (c <= ' ' || c > '~') return false;
  }
  return allow_empty || n > 0;
}
}  // namespace

bool valid_net(const NetSettings& n) {
  return printable_word(n.wifi_ssid, kSsidMax, true) &&
         printable_word(n.wifi_pass, kSecretMax, true) &&
         printable_word(n.mqtt_host, kHostMax, true) && n.mqtt_port != 0 &&
         printable_word(n.mqtt_user, kUserMax, true) &&
         printable_word(n.mqtt_pass, kSecretMax, true);
}

bool net_configured(const NetSettings& n) {
  return n.wifi_ssid[0] != '\0' && n.mqtt_host[0] != '\0';
}

bool valid_console_pass(const char* p) {
  if (p == nullptr) return false;
  const size_t n = std::strlen(p);
  return n == 0 || (n >= kConsolePassMin && printable_word(p, kConsolePassMax, false));
}

bool valid_probe_cal(const ProbeCal& c) {
  if (c.r1 == 0 && c.r2 == 0 && c.offset_f == 0) return true;
  // Written so that a NaN fails.
  return c.r1 >= 500 && c.r1 <= 2000 && c.r2 >= 5000 && c.r2 <= 20000 && c.offset_f >= -10 &&
         c.offset_f <= 10;
}

Config::Config() { reset(); }

void Config::reset() {
  for (size_t i = 0; i < kKeyCount; ++i) values_[i] = kKeys[i].def;
  control_mode_ = ControlMode::Manual;
  uv_reset_     = UvReset::Hold;
  valve_reset_  = ValveReset::Reopen;
  for (FeatureMode& m : features_) m = FeatureMode::Off;
  for (bool& s : spares_) s = false;
  for (AlertNotify& n : notify_) n = AlertNotify::Default;
  std::snprintf(device_id_, sizeof device_id_, "%s", kDefaultDeviceId);
  std::snprintf(droplet_prefix_, sizeof droplet_prefix_, "%s", kDefaultDropletPrefix);
  ct_gain_ = kCtGainDefault;
  std::memset(cal_, 0, sizeof cal_);
  std::memset(probe_cal_, 0, sizeof probe_cal_);
  std::memset(&net_, 0, sizeof net_);
  std::memset(console_pass_, 0, sizeof console_pass_);
  net_.mqtt_port = 1883;
  std::snprintf(net_.mqtt_user, sizeof net_.mqtt_user, "%s", "aqualink");
  ++revision_;
}

bool Config::setNet(const NetSettings& n) {
  if (!valid_net(n)) return false;
  NetSettings clean{};
  std::snprintf(clean.wifi_ssid, sizeof clean.wifi_ssid, "%s", n.wifi_ssid);
  std::snprintf(clean.wifi_pass, sizeof clean.wifi_pass, "%s", n.wifi_pass);
  std::snprintf(clean.mqtt_host, sizeof clean.mqtt_host, "%s", n.mqtt_host);
  clean.mqtt_port = n.mqtt_port;
  std::snprintf(clean.mqtt_user, sizeof clean.mqtt_user, "%s", n.mqtt_user);
  std::snprintf(clean.mqtt_pass, sizeof clean.mqtt_pass, "%s", n.mqtt_pass);
  if (std::memcmp(&clean, &net_, sizeof clean) == 0) return true;
  net_ = clean;
  ++revision_;
  return true;
}

bool Config::setConsolePass(const char* p) {
  if (!valid_console_pass(p)) return false;
  if (std::strcmp(p, console_pass_) == 0) return true;
  std::snprintf(console_pass_, sizeof console_pass_, "%s", p);
  ++revision_;
  return true;
}

uint32_t Config::u32(Key key) const {
  double x = get(key);
  return std::isfinite(x) && x >= 0 ? static_cast<uint32_t>(x) : 0;
}
float Config::real(Key key) const { return static_cast<float>(get(key)); }
bool  Config::flag(Key key) const { return get(key) != 0.0 && !std::isnan(get(key)); }
bool  Config::isSet(Key key) const { return !std::isnan(get(key)); }

SetError Config::crossCheck(const double* x, Key* a, Key* b) {
  auto broken = [&](Key p, Key q) {
    if (a != nullptr) *a = p;
    if (b != nullptr) *b = q;
    return SetError::CrossKey;
  };
  if (!ge(v(x, Key::LampAlarmD), v(x, Key::LampWarnD))) {
    return broken(Key::LampAlarmD, Key::LampWarnD);
  }
  if (!gt(v(x, Key::LpWarnPsi), v(x, Key::LpAlarmPsi))) {
    return broken(Key::LpWarnPsi, Key::LpAlarmPsi);
  }
  if (!gt(v(x, Key::PumpOnA), v(x, Key::PumpOffA))) return broken(Key::PumpOnA, Key::PumpOffA);
  return SetError::Ok;
}

SetError Config::apply(const Change* changes, size_t n, size_t* bad) {
  double next[kKeyCount];
  std::memcpy(next, values_, sizeof next);
  bool persisted = false;
  for (size_t i = 0; i < n; ++i) {
    SetError e = check(changes[i].key, changes[i].value);
    if (e != SetError::Ok) {
      if (bad) *bad = i;
      return e;
    }
    // Unset is NaN, which never compares equal: setting one always counts as a change.
    persisted |= info(changes[i].key).persisted && next[idx(changes[i].key)] != changes[i].value;
    next[idx(changes[i].key)] = changes[i].value;
  }
  Key a = Key::Count, b = Key::Count;
  if (crossCheck(next, &a, &b) != SetError::Ok) {
    for (size_t i = n; bad != nullptr && i-- > 0;) {
      if (changes[i].key == a || changes[i].key == b) *bad = i;
    }
    return SetError::CrossKey;
  }
  std::memcpy(values_, next, sizeof next);
  if (persisted) ++revision_;
  return SetError::Ok;
}

SetError Config::set(Key key, double value) {
  Change c{key, value};
  return apply(&c, 1);
}

void Config::setControlMode(ControlMode m) {
  if (m == control_mode_) return;
  control_mode_ = m;
  ++revision_;
}

void Config::setUvReset(UvReset v) {
  if (v == uv_reset_) return;
  uv_reset_ = v;
  ++revision_;
}

void Config::setValveReset(ValveReset v) {
  if (v == valve_reset_) return;
  valve_reset_ = v;
  ++revision_;
}

FeatureMode Config::feature(Feature f) const {
  const size_t i = static_cast<size_t>(f);
  return i < kFeatureCount ? features_[i] : FeatureMode::Off;
}

void Config::setFeature(Feature f, FeatureMode m) {
  const size_t i = static_cast<size_t>(f);
  if (i >= kFeatureCount || m > FeatureMode::On || features_[i] == m) return;
  features_[i] = m;
  ++revision_;
}

bool Config::spareEnabled(Spare s) const {
  const size_t i = static_cast<size_t>(s);
  return i < kSpareCount && spares_[i];
}

void Config::setSpareEnabled(Spare s, bool on) {
  const size_t i = static_cast<size_t>(s);
  if (i >= kSpareCount || spares_[i] == on) return;
  spares_[i] = on;
  ++revision_;
}

AlertNotify Config::alertNotify(alerts::AlertId id) const {
  const size_t i = static_cast<size_t>(id);
  return i < alerts::kAlertCount ? notify_[i] : AlertNotify::Default;
}

bool Config::setAlertNotify(alerts::AlertId id, AlertNotify n) {
  const size_t i = static_cast<size_t>(id);
  if (i >= alerts::kAlertCount || n > AlertNotify::Notify ||
      alerts::info(id).cls == alerts::AlertClass::Safety) {
    return false;
  }
  if (notify_[i] == n) return true;
  notify_[i] = n;
  ++revision_;
  return true;
}

bool Config::alertLogOnly(alerts::AlertId id) const {
  const alerts::AlertInfo& ai = alerts::info(id);
  if (ai.cls == alerts::AlertClass::Safety) return false;
  const AlertNotify n = alertNotify(id);
  return n == AlertNotify::Default ? ai.log_only : n == AlertNotify::LogOnly;
}

bool Config::setDropletPrefix(const char* p) {
  if (!valid_droplet_prefix(p)) return false;
  if (std::strcmp(p, droplet_prefix_) == 0) return true;
  std::snprintf(droplet_prefix_, sizeof droplet_prefix_, "%s", p);
  ++revision_;
  return true;
}

bool Config::setCtGain(float v_per_a) {
  if (!valid_ct_gain(v_per_a)) return false;
  if (v_per_a == ct_gain_) return true;
  ct_gain_ = v_per_a;
  ++revision_;
  return true;
}

bool Config::setDeviceId(const char* id) {
  if (!valid_device_id(id)) return false;
  if (std::strcmp(id, device_id_) == 0) return true;
  std::snprintf(device_id_, sizeof device_id_, "%s", id);
  ++revision_;
  return true;
}

bool Config::setCalibration(size_t ch, const ChannelCal& cal) {
  if (ch >= kCalChannels || !valid_cal(cal)) return false;
  ChannelCal clean{};
  clean.n = cal.n;
  for (size_t i = 0; i < cal.n; ++i) clean.pts[i] = cal.pts[i];
  cal_[ch] = clean;
  ++revision_;
  return true;
}

ProbeCal Config::probeCal(size_t i) const {
  if (!probeCalibrated(i)) return {kR1Nominal, kR2Nominal, 0};
  return probe_cal_[i];
}

bool Config::setProbeCal(size_t i, const ProbeCal& cal) {
  if (i >= kProbeCals || !valid_probe_cal(cal)) return false;
  probe_cal_[i] = cal;
  ++revision_;
  return true;
}

bool Config::loadValue(Key key, double value) {
  if (check(key, value) != SetError::Ok) return false;
  values_[idx(key)] = value;
  return true;
}

size_t Config::repairCrossKeys() {
  struct Pair {
    Key a, b;
  };
  const Pair pairs[] = {{Key::LampAlarmD, Key::LampWarnD},
                        {Key::LpWarnPsi, Key::LpAlarmPsi},
                        {Key::PumpOnA, Key::PumpOffA}};
  size_t n = 0;
  for (const Pair& p : pairs) {
    double one[kKeyCount];
    for (size_t i = 0; i < kKeyCount; ++i) one[i] = kKeys[i].def;  // others at defaults
    one[idx(p.a)] = values_[idx(p.a)];
    one[idx(p.b)] = values_[idx(p.b)];
    if (crossCheck(one) != SetError::Ok) {
      values_[idx(p.a)] = info(p.a).def;
      values_[idx(p.b)] = info(p.b).def;
      ++n;
    }
  }
  return n;
}

}  // namespace aqualink::config

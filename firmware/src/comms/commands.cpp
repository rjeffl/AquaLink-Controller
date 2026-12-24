// SPDX-License-Identifier: MIT
//
// Inbound MQTT command validation (contract §4.7). Task FW-07. Arduino-free.

#include "comms/commands.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstring>
#include <initializer_list>

#include "logic/controller.h"
#include "logic/interlock.h"

namespace aqualink::comms {

namespace {

Inbound reject(const char* code) {
  Inbound r;
  r.code = code;
  return r;
}

Inbound with(Action a, uint8_t arg = 0) {
  Inbound r;
  r.action = a;
  r.arg    = arg;
  return r;
}

// Bare-string payload: an exact, case-sensitive match (step 2).
bool bare_is(const uint8_t* p, size_t len, const char* word) {
  return len == std::strlen(word) && std::memcmp(p, word, len) == 0;
}

// Steps 2 and 3 for a JSON topic: a valid object, else `malformed`.
bool parse_object(const uint8_t* p, size_t len, JsonDocument& doc) {
  if (deserializeJson(doc, reinterpret_cast<const char*>(p), len) != DeserializationError::Ok) {
    return false;
  }
  return doc.is<JsonObject>();
}

Inbound uv(const uint8_t* p, size_t len) {
  using interlock::UvCmd;
  if (bare_is(p, len, "on"))   return with(Action::Uv, static_cast<uint8_t>(UvCmd::On));
  if (bare_is(p, len, "off"))  return with(Action::Uv, static_cast<uint8_t>(UvCmd::Off));
  if (bare_is(p, len, "auto")) return with(Action::Uv, static_cast<uint8_t>(UvCmd::Auto));
  return reject("malformed");
}

Inbound valve(const uint8_t* p, size_t len) {
  using interlock::ValveCmd;
  if (bare_is(p, len, "open_request")) {
    return with(Action::Valve, static_cast<uint8_t>(ValveCmd::OpenRequest));
  }
  if (bare_is(p, len, "auto"))   return with(Action::Valve, static_cast<uint8_t>(ValveCmd::Auto));
  if (bare_is(p, len, "closed")) return with(Action::Valve, static_cast<uint8_t>(ValveCmd::Closed));
  // FR-V5: there is no `open` or force-open payload.
  return reject("malformed");
}

// §4.2b.
Inbound system(const uint8_t* p, size_t len) {
  using interlock::SystemCmd;
  if (bare_is(p, len, "on"))  return with(Action::System, static_cast<uint8_t>(SystemCmd::On));
  if (bare_is(p, len, "off")) return with(Action::System, static_cast<uint8_t>(SystemCmd::Off));
  return reject("malformed");
}

// §4.5.
Inbound hydrant(const uint8_t* p, size_t len) {
  if (bare_is(p, len, "on"))  return with(Action::Hydrant, 1);
  if (bare_is(p, len, "off")) return with(Action::Hydrant, 0);
  return reject("malformed");
}

// §4.2a. The topic names the relay, and only these three exist: no payload reaches K1 or the
// AC relay (FR-A9).
bool spare_topic(const char* rel_topic, config::Spare* out) {
  static constexpr struct {
    const char*   topic;
    config::Spare relay;
  } kTopics[] = {{"cmd/relay2", config::Spare::Relay2},
                 {"cmd/relay3", config::Spare::Relay3},
                 {"cmd/relay4", config::Spare::Relay4}};
  for (const auto& t : kTopics) {
    if (std::strcmp(rel_topic, t.topic) != 0) continue;
    *out = t.relay;
    return true;
  }
  return false;
}

Inbound spare_relay(config::Spare relay, const uint8_t* p, size_t len) {
  const bool on = bare_is(p, len, "on");
  if (!on && !bare_is(p, len, "off")) return reject("malformed");
  Inbound r = with(Action::SpareRelay, on ? 1 : 0);
  r.spare   = relay;
  return r;
}

Inbound away(const uint8_t* p, size_t len) {
  JsonDocument doc;
  if (!parse_object(p, len, doc)) return reject("malformed");
  JsonVariantConst st = doc["state"];
  if (!st.is<const char*>()) return reject("malformed");
  const char* v = st.as<const char*>();
  if (std::strcmp(v, "home") == 0) return with(Action::Away, 0);
  if (std::strcmp(v, "away") == 0) return with(Action::Away, 1);
  return reject("unknown_value");
}

// `v` as one of the listed enum values, by wire name.
template <typename E>
bool one_of(const char* v, std::initializer_list<E> all, uint8_t* out) {
  for (E e : all) {
    if (std::strcmp(v, config::wire(e)) != 0) continue;
    *out = static_cast<uint8_t>(e);
    return true;
  }
  return false;
}

// "feature.pump" with prefix "feature." -> "pump"; nullptr without the prefix.
const char* after(const char* name, const char* prefix) {
  const size_t n = std::strlen(prefix);
  return std::strncmp(name, prefix, n) == 0 ? name + n : nullptr;
}

// §4.6a. A safety alert parses, and logic refuses it with `requires_panel`.
bool parse_setting(const char* name, const char* v, config::SettingChange* c) {
  using config::Setting;
  if (std::strcmp(name, "control_mode") == 0) {
    c->setting = Setting::ControlMode;
    return one_of(v, {config::ControlMode::Manual, config::ControlMode::Auto}, &c->value);
  }
  if (std::strcmp(name, "uv_reset") == 0) {
    c->setting = Setting::UvReset;
    return one_of(v, {config::UvReset::Off, config::UvReset::Hold}, &c->value);
  }
  if (std::strcmp(name, "valve_reset") == 0) {
    c->setting = Setting::ValveReset;
    return one_of(v, {config::ValveReset::Close, config::ValveReset::Reopen,
                      config::ValveReset::Hold}, &c->value);
  }
  if (const char* f = after(name, "feature.")) {
    c->setting = Setting::Feature;
    config::FeatureMode m;
    if (!config::parse_feature(f, &c->feature) || !config::parse_feature_mode(v, &m)) return false;
    c->value = static_cast<uint8_t>(m);
    return true;
  }
  if (const char* s = after(name, "spare.")) {
    c->setting    = Setting::Spare;
    const bool on = std::strcmp(v, "enable") == 0;
    c->value      = on ? 1 : 0;
    return config::parse_spare(s, &c->spare) && (on || std::strcmp(v, "disable") == 0);
  }
  if (const char* a = after(name, "alert.")) {
    c->setting = Setting::Alert;
    return alerts::parse_id(a, &c->alert) &&
           one_of(v, {config::AlertNotify::Default, config::AlertNotify::LogOnly,
                      config::AlertNotify::Notify}, &c->value);
  }
  return false;
}

Inbound setting(const uint8_t* p, size_t len) {
  JsonDocument doc;
  if (!parse_object(p, len, doc)) return reject("malformed");
  JsonVariantConst name = doc["setting"], value = doc["value"];
  if (!name.is<const char*>() || !value.is<const char*>()) return reject("malformed");
  Inbound r = with(Action::Setting);
  if (!parse_setting(name.as<const char*>(), value.as<const char*>(), &r.setting)) {
    return reject("unknown_value");
  }
  return r;
}

Inbound service(const uint8_t* p, size_t len) {
  JsonDocument doc;
  if (!parse_object(p, len, doc)) return reject("malformed");
  JsonVariantConst act = doc["action"];
  if (!act.is<const char*>()) return reject("malformed");
  const char* a = act.as<const char*>();
  if (std::strcmp(a, "ack") == 0) {
    JsonVariantConst id = doc["id"];
    if (!id.is<const char*>()) return reject("malformed");
    alerts::AlertId aid;
    if (!alerts::parse_id(id.as<const char*>(), &aid)) return reject("unknown_value");
    Inbound r = with(Action::Ack);
    r.alert   = aid;
    return r;
  }
  if (std::strcmp(a, "ack_info_alerts") == 0) return with(Action::AckInfoAlerts);
  if (std::strcmp(a, "lamp_replaced") == 0) return with(Action::LampReplaced);
  if (std::strcmp(a, "filter_replaced") == 0) return with(Action::FilterReplaced);
  if (std::strcmp(a, "reset_baseline") == 0) {
    JsonVariantConst target = doc["target"];
    if (!target.is<const char*>()) return reject("malformed");
    for (uint8_t i = 0; i < static_cast<uint8_t>(controller::Baseline::Count); ++i) {
      if (std::strcmp(target.as<const char*>(),
                      controller::wire(static_cast<controller::Baseline>(i))) == 0) {
        return with(Action::ResetBaseline, i);
      }
    }
  }
  return reject("unknown_value");
}

// §4.6. One bad key rejects the whole message, so `set` is used only if this passes.
Inbound config_values(const uint8_t* p, size_t len, ConfigSet* set) {
  JsonDocument doc;
  if (!parse_object(p, len, doc)) return reject("malformed");
  JsonVariantConst  schema = doc["schema"];
  JsonObjectConst   values = doc["values"];
  if (!schema.is<int32_t>() || values.isNull() || values.size() == 0) return reject("malformed");
  if (schema.as<int32_t>() != config::kSchema) return reject("schema_mismatch");
  set->n = 0;
  for (JsonPairConst kv : values) {
    config::Key key;
    if (!config::parse_key(kv.key().c_str(), &key)) return reject("unknown_value");
    const config::KeyInfo& ki  = config::info(key);
    JsonVariantConst       v   = kv.value();
    Inbound                bad = reject("malformed");
    bad.key                    = ki.name;
    if (set->n >= config::kKeyCount) return bad;  // a key given twice
    double x = 0;
    if (ki.type == config::Type::Bool) {
      if (!v.is<bool>()) return bad;
      x = v.as<bool>() ? 1 : 0;
    } else {
      if (!v.is<double>()) return bad;  // a JSON boolean or string isn't one
      // ArduinoJson keeps a short number as a float, so 0.01 would read below its own limit.
      x = v.as<double>();
      if (ki.type == config::Type::Real) x = std::round(x * 1e6) / 1e6;
    }
    const config::SetError e = config::check(key, x);
    if (e != config::SetError::Ok) {
      bad.code = config::wire(e);
      return bad;
    }
    set->changes[set->n++] = config::Change{key, x};
  }
  return with(Action::Config);
}

}  // namespace

Inbound validate(const char* rel_topic, const uint8_t* payload, size_t len, bool retained,
                 ConfigSet* set) {
  if (rel_topic == nullptr) return reject("unknown_value");
  const bool is_system  = std::strcmp(rel_topic, "cmd/system") == 0;
  const bool is_setting = std::strcmp(rel_topic, "cmd/setting") == 0;
  if (retained && (is_system || is_setting)) return reject("retained");
  const bool config = std::strcmp(rel_topic, "cmd/config") == 0;
  if (len > (config ? kConfigMaxBytes : kCmdMaxBytes)) return reject("too_large");
  if (payload == nullptr && len != 0) return reject("malformed");
  if (is_system) return system(payload, len);
  if (is_setting) return setting(payload, len);
  if (std::strcmp(rel_topic, "cmd/uv") == 0) return uv(payload, len);
  if (std::strcmp(rel_topic, "cmd/valve") == 0) return valve(payload, len);
  if (std::strcmp(rel_topic, "cmd/away") == 0) return away(payload, len);
  if (std::strcmp(rel_topic, "cmd/service") == 0) return service(payload, len);
  if (config && set != nullptr) return config_values(payload, len, set);
  config::Spare relay;
  if (spare_topic(rel_topic, &relay)) return spare_relay(relay, payload, len);
  if (std::strcmp(rel_topic, "cmd/hydrant") == 0) return hydrant(payload, len);
  // Anything unlisted.
  return reject("unknown_value");
}

}  // namespace aqualink::comms

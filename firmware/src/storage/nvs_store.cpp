// SPDX-License-Identifier: MIT
//
// Config and latch persistence (FR-C1, FR-C2, FR-UV7). Task FW-02. Arduino-free.
//
// "cfg" layout, little-endian:
//   magic "AQCF" | schema u16 | payload length u16 | CRC-32 of payload u32 | payload
// Payload: records of  id u8 | length u8 | data.
//   1–63     tunable, by config::KeyInfo::store_id; data = IEEE-754 double
//   100      control_mode; data = u8 (0 manual, 1 auto)
//   101      device_id; data = the characters, no NUL
//   102      network credentials; data = ssid, wifi pass, mqtt host, mqtt user, mqtt pass,
//            each length u8 + characters, then mqtt port u16
//   103      console password (FW-19); data = the characters, no NUL. Absent = unset
//   104      uv_reset (FW-23); data = u8 (0 off, 1 hold)
//   105      valve_reset (FW-23); data = u8 (0 close, 1 reopen, 2 hold)
//   106      per-alert log-only settings (FW-25); data = n × (alert ID u8, config::AlertNotify
//            u8), only those not at the default
//   107      spare I/O enables (FW-26); data = u8, bit n = config::Spare n. Absent or
//            unreadable = all off
//   108      the Droplet's topic prefix (FW-13); data = the characters, no NUL. Absent = the default
//   109      the CT gain (FW-14); data = V per A f32. Absent = the default
//   110 + ch calibration for channel ch; data = n u8, then n × (volts f32, psi f32)
//   120 + f  feature setting (FW-25), f = config::Feature; data = u8 (0 off, 1 observe, 2 on).
//            Absent or unreadable = off
//   130 + i  temperature calibration for probe i (FW-24); data = r1 f32, r2 f32, offset f32.
//            Absent = uncalibrated
// A reader skips IDs it doesn't know, so a dropped setting needs no migration step.
//
// "latch" layout: magic "AQLT" | version u8 | mask u8 | n × raised unix s i64 | CRC-32 u32
// over everything before it. n is 5 in version 2 (FW-27: interlock_fault) and 4 in version 1,
// which still loads. Firmware from before version 2 reads a version 2 record as corrupt, and
// so latches everything.

#include "storage/nvs_store.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "log/log.h"

namespace aqualink::storage {

using config::Config;
using config::Key;

namespace {

constexpr const char* kTag = "store";

constexpr uint8_t kMagicCfg[4]   = {'A', 'Q', 'C', 'F'};
constexpr uint8_t kMagicLatch[4] = {'A', 'Q', 'L', 'T'};
constexpr size_t  kCfgHeader     = 12;
constexpr uint8_t kLatchVersion  = 2;
constexpr size_t  kLatchCountV1  = 4;
constexpr size_t  latch_len(size_t n) { return 4 + 1 + 1 + 8 * n + 4; }
constexpr size_t  kLatchLen      = latch_len(kLatchCount);

constexpr uint8_t kIdControlMode = 100;
constexpr uint8_t kIdDeviceId    = 101;
constexpr uint8_t kIdNet         = 102;
constexpr uint8_t kIdConsolePass = 103;
constexpr uint8_t kIdUvReset     = 104;
constexpr uint8_t kIdValveReset  = 105;
constexpr uint8_t kIdAlertNotify = 106;
constexpr uint8_t kIdSpares      = 107;
constexpr uint8_t kIdDropletPrefix = 108;
constexpr uint8_t kIdCtGain      = 109;
constexpr uint8_t kIdCalBase     = 110;
constexpr uint8_t kIdFeatureBase = 120;
constexpr uint8_t kIdProbeCal    = 130;

void put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}
uint64_t get64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}
void putf64(uint8_t* p, double d) {
  uint64_t u;
  std::memcpy(&u, &d, 8);
  put64(p, u);
}
double getf64(const uint8_t* p) {
  uint64_t u = get64(p);
  double   d;
  std::memcpy(&d, &u, 8);
  return d;
}
void putf32(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  put32(p, u);
}
float getf32(const uint8_t* p) {
  uint32_t u = get32(p);
  float    f;
  std::memcpy(&f, &u, 4);
  return f;
}

// Appends one record; false if it doesn't fit.
bool put_record(uint8_t* out, size_t cap, size_t* pos, uint8_t id, const uint8_t* data,
                size_t len) {
  if (len > 255 || *pos + 2 + len > cap) return false;
  out[(*pos)++] = id;
  out[(*pos)++] = static_cast<uint8_t>(len);
  std::memcpy(out + *pos, data, len);
  *pos += len;
  return true;
}

void set_reason(LoadReport& r, const char* fmt, unsigned a, unsigned b) {
  std::snprintf(r.reason, sizeof r.reason, fmt, a, b);
}

}  // namespace

uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

const char* wire(LoadStatus s) {
  switch (s) {
    case LoadStatus::FirstBoot: return "first_boot";
    case LoadStatus::Loaded: return "loaded";
    case LoadStatus::Migrated: return "migrated";
    case LoadStatus::ReadError: return "read_error";
    default: return "reset";
  }
}

// Schema 1 is the first; later schemas add their steps here.
static const Migration kMigrationTable[1] = {{0, nullptr}};
const Migration* const kMigrations     = kMigrationTable;
const size_t           kMigrationCount = 0;

size_t encode_config(const Config& cfg, uint8_t* out, size_t cap) {
  if (cap < kCfgHeader) return 0;
  size_t pos = kCfgHeader;
  uint8_t buf[1 + 8 * config::kCalMaxPoints];

  for (size_t i = 0; i < config::kKeyCount; ++i) {
    Key                     k  = static_cast<Key>(i);
    const config::KeyInfo&  ki = config::info(k);
    if (!ki.persisted || !cfg.isSet(k)) continue;
    putf64(buf, cfg.get(k));
    if (!put_record(out, cap, &pos, ki.store_id, buf, 8)) return 0;
  }
  buf[0] = static_cast<uint8_t>(cfg.controlMode());
  if (!put_record(out, cap, &pos, kIdControlMode, buf, 1)) return 0;
  buf[0] = static_cast<uint8_t>(cfg.uvReset());
  if (!put_record(out, cap, &pos, kIdUvReset, buf, 1)) return 0;
  buf[0] = static_cast<uint8_t>(cfg.valveReset());
  if (!put_record(out, cap, &pos, kIdValveReset, buf, 1)) return 0;
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    buf[0] = static_cast<uint8_t>(cfg.feature(static_cast<config::Feature>(i)));
    if (!put_record(out, cap, &pos, static_cast<uint8_t>(kIdFeatureBase + i), buf, 1)) return 0;
  }
  buf[0] = 0;
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    if (cfg.spareEnabled(static_cast<config::Spare>(i))) buf[0] |= static_cast<uint8_t>(1u << i);
  }
  if (!put_record(out, cap, &pos, kIdSpares, buf, 1)) return 0;
  {
    uint8_t set[2 * alerts::kAlertCount];
    size_t  n = 0;
    for (size_t i = 0; i < alerts::kAlertCount; ++i) {
      const config::AlertNotify an = cfg.alertNotify(static_cast<alerts::AlertId>(i));
      if (an == config::AlertNotify::Default) continue;
      set[n++] = static_cast<uint8_t>(i);
      set[n++] = static_cast<uint8_t>(an);
    }
    if (n > 0 && !put_record(out, cap, &pos, kIdAlertNotify, set, n)) return 0;
  }
  const char* id = cfg.deviceId();
  if (!put_record(out, cap, &pos, kIdDeviceId, reinterpret_cast<const uint8_t*>(id),
                  std::strlen(id)))
    return 0;
  const char* prefix = cfg.dropletPrefix();
  if (!put_record(out, cap, &pos, kIdDropletPrefix, reinterpret_cast<const uint8_t*>(prefix),
                  std::strlen(prefix)))
    return 0;
  uint8_t gain[4];
  putf32(gain, cfg.ctGain());
  if (!put_record(out, cap, &pos, kIdCtGain, gain, sizeof gain)) return 0;
  {
    const config::NetSettings& n = cfg.net();
    uint8_t net[5 * (1 + 64) + 2];
    size_t  np = 0;
    for (const char* s : {n.wifi_ssid, n.wifi_pass, n.mqtt_host, n.mqtt_user, n.mqtt_pass}) {
      const size_t len = std::strlen(s);
      net[np++]        = static_cast<uint8_t>(len);
      std::memcpy(net + np, s, len);
      np += len;
    }
    put16(net + np, n.mqtt_port);
    np += 2;
    if (np > 255 || !put_record(out, cap, &pos, kIdNet, net, np)) return 0;
  }
  {
    const char* p = cfg.consolePass();
    if (!put_record(out, cap, &pos, kIdConsolePass, reinterpret_cast<const uint8_t*>(p),
                    std::strlen(p)))
      return 0;
  }
  for (size_t ch = 0; ch < config::kCalChannels; ++ch) {
    const config::ChannelCal& c = cfg.calibration(ch);
    buf[0]                      = c.n;
    for (size_t i = 0; i < c.n; ++i) {
      putf32(buf + 1 + 8 * i, c.pts[i].volts);
      putf32(buf + 5 + 8 * i, c.pts[i].psi);
    }
    if (!put_record(out, cap, &pos, static_cast<uint8_t>(kIdCalBase + ch), buf, 1 + 8 * c.n))
      return 0;
  }

  for (size_t i = 0; i < config::kProbeCals; ++i) {
    if (!cfg.probeCalibrated(i)) continue;
    const config::ProbeCal c = cfg.probeCal(i);
    putf32(buf, c.r1);
    putf32(buf + 4, c.r2);
    putf32(buf + 8, c.offset_f);
    if (!put_record(out, cap, &pos, static_cast<uint8_t>(kIdProbeCal + i), buf, 12)) return 0;
  }

  size_t payload = pos - kCfgHeader;
  if (payload > UINT16_MAX) return 0;
  std::memcpy(out, kMagicCfg, 4);
  put16(out + 4, config::kSchema);
  put16(out + 6, static_cast<uint16_t>(payload));
  put32(out + 8, crc32(out + kCfgHeader, payload));
  return pos;
}

LoadReport decode_config(const uint8_t* data, size_t len, Config& cfg, const Migration* steps,
                         size_t n_steps, uint16_t current) {
  LoadReport r{};
  cfg.reset();
  r.status = LoadStatus::Reset;
  r.warn   = true;

  if (!data || len == 0) {
    r.status = LoadStatus::FirstBoot;
    r.warn   = false;
    std::snprintf(r.reason, sizeof r.reason, "No stored config, defaults");
    return r;
  }
  if (len < kCfgHeader || std::memcmp(data, kMagicCfg, 4) != 0) {
    std::snprintf(r.reason, sizeof r.reason, "Stored config unreadable, defaults");
    return r;
  }
  const uint16_t schema  = get16(data + 4);
  const size_t   payload = get16(data + 6);
  r.stored_schema        = schema;
  if (kCfgHeader + payload != len || crc32(data + kCfgHeader, payload) != get32(data + 8)) {
    std::snprintf(r.reason, sizeof r.reason, "Stored config CRC failed, defaults");
    return r;
  }
  if (schema > current || schema == 0) {
    set_reason(r, "Config schema %u, firmware %u: defaults", schema, current);
    return r;
  }

  // Pass 1: tunables into a raw table, so migration steps can rewrite them.
  RawTunables raw{};
  for (size_t pos = kCfgHeader; pos + 2 <= len;) {
    uint8_t id = data[pos], n = data[pos + 1];
    if (pos + 2 + n > len) break;
    if (id >= 1 && id < kMaxStoreId && n == 8) {
      raw.present[id] = true;
      raw.value[id]   = getf64(data + pos + 2);
    }
    pos += 2 + n;
  }

  // Migrate forward, one step per schema.
  for (uint16_t from = schema; from < current; ++from) {
    const Migration* m = nullptr;
    for (size_t i = 0; i < n_steps; ++i) {
      if (steps[i].from == from) m = &steps[i];
    }
    if (!m || !m->step) {
      set_reason(r, "No migration from config schema %u to %u: defaults", from,
                 static_cast<unsigned>(from + 1));
      return r;
    }
    m->step(raw);
  }

  // Apply tunables. A key absent from the record keeps its default (a key newer than the
  // record); one that fails its check takes the default and counts.
  for (uint8_t id = 1; id < kMaxStoreId; ++id) {
    Key k;
    if (!raw.present[id] || !config::key_for_store_id(id, &k)) continue;
    if (!config::info(k).persisted) continue;
    if (!cfg.loadValue(k, raw.value[id])) ++r.defaulted;
  }
  r.defaulted += 2 * cfg.repairCrossKeys();

  // Pass 2: local settings.
  for (size_t pos = kCfgHeader; pos + 2 <= len;) {
    uint8_t        id = data[pos], n = data[pos + 1];
    const uint8_t* d  = data + pos + 2;
    if (pos + 2 + n > len) break;
    pos += 2 + n;
    if (id == kIdControlMode) {
      if (n == 1 && d[0] <= 1) {
        cfg.setControlMode(static_cast<config::ControlMode>(d[0]));
      } else {
        ++r.defaulted;
      }
    } else if (id == kIdUvReset) {
      // Unreadable: the valve and UV both off at a reset, not the default.
      const bool ok = n == 1 && d[0] <= static_cast<uint8_t>(config::UvReset::Hold);
      cfg.setUvReset(ok ? static_cast<config::UvReset>(d[0]) : config::UvReset::Off);
      if (!ok) ++r.defaulted;
    } else if (id == kIdValveReset) {
      const bool ok = n == 1 && d[0] <= static_cast<uint8_t>(config::ValveReset::Hold);
      cfg.setValveReset(ok ? static_cast<config::ValveReset>(d[0]) : config::ValveReset::Close);
      if (!ok) ++r.defaulted;
    } else if (id >= kIdFeatureBase && id < kIdFeatureBase + config::kFeatureCount) {
      const bool ok = n == 1 && d[0] <= static_cast<uint8_t>(config::FeatureMode::On);
      cfg.setFeature(static_cast<config::Feature>(id - kIdFeatureBase),
                     ok ? static_cast<config::FeatureMode>(d[0]) : config::FeatureMode::Off);
      if (!ok) ++r.defaulted;
    } else if (id == kIdSpares) {
      const bool ok = n == 1 && (d[0] >> config::kSpareCount) == 0;
      for (size_t i = 0; i < config::kSpareCount; ++i) {
        cfg.setSpareEnabled(static_cast<config::Spare>(i), ok && (d[0] >> i & 1));
      }
      if (!ok) ++r.defaulted;
    } else if (id == kIdAlertNotify) {
      // An alert this firmware doesn't know, or a safety one, is refused and counted.
      for (size_t i = 0; i + 1 < n; i += 2) {
        if (d[i] >= alerts::kAlertCount ||
            !cfg.setAlertNotify(static_cast<alerts::AlertId>(d[i]),
                                static_cast<config::AlertNotify>(d[i + 1]))) {
          ++r.defaulted;
        }
      }
      if (n % 2 != 0) ++r.defaulted;
    } else if (id == kIdDeviceId) {
      char s[config::kDeviceIdMax + 1] = {};
      if (n <= config::kDeviceIdMax) std::memcpy(s, d, n);
      if (n > config::kDeviceIdMax || !cfg.setDeviceId(s)) ++r.defaulted;
    } else if (id == kIdDropletPrefix) {
      char       s[config::kDropletPrefixMax + 1] = {};
      const bool fits = n <= config::kDropletPrefixMax;
      if (fits) std::memcpy(s, d, n);
      if (!fits || std::strlen(s) != n || !cfg.setDropletPrefix(s)) ++r.defaulted;
    } else if (id == kIdCtGain) {
      if (n != 4 || !cfg.setCtGain(getf32(d))) ++r.defaulted;
    } else if (id == kIdNet) {
      config::NetSettings net{};
      char* fields[] = {net.wifi_ssid, net.wifi_pass, net.mqtt_host, net.mqtt_user,
                        net.mqtt_pass};
      const size_t caps[] = {sizeof net.wifi_ssid, sizeof net.wifi_pass, sizeof net.mqtt_host,
                             sizeof net.mqtt_user, sizeof net.mqtt_pass};
      size_t p  = 0;
      bool   ok = true;
      for (size_t f = 0; f < 5 && ok; ++f) {
        ok = p < n && d[p] < caps[f] && p + 1 + d[p] <= n;
        if (ok) {
          std::memcpy(fields[f], d + p + 1, d[p]);
          p += 1 + d[p];
        }
      }
      ok = ok && p + 2 == n;
      if (ok) {
        net.mqtt_port = get16(d + p);
        ok            = cfg.setNet(net);
      }
      if (!ok) ++r.defaulted;
    } else if (id == kIdConsolePass) {
      char s[config::kConsolePassMax + 1] = {};
      if (n <= config::kConsolePassMax) std::memcpy(s, d, n);
      if (n > config::kConsolePassMax || !cfg.setConsolePass(s)) ++r.defaulted;
    } else if (id >= kIdCalBase && id < kIdCalBase + config::kCalChannels) {
      config::ChannelCal c{};
      bool               ok = n >= 1 && d[0] <= config::kCalMaxPoints && n == 1 + 8 * d[0];
      if (ok) {
        c.n = d[0];
        for (size_t i = 0; i < c.n; ++i) {
          c.pts[i].volts = getf32(d + 1 + 8 * i);
          c.pts[i].psi   = getf32(d + 5 + 8 * i);
        }
        ok = cfg.setCalibration(id - kIdCalBase, c);
      }
      if (!ok) ++r.defaulted;
    } else if (id >= kIdProbeCal && id < kIdProbeCal + config::kProbeCals) {
      const bool ok = n == 12 && cfg.setProbeCal(id - kIdProbeCal, {getf32(d), getf32(d + 4),
                                                                   getf32(d + 8)});
      if (!ok) ++r.defaulted;
    }
  }

  if (schema < current) {
    r.status = LoadStatus::Migrated;
    set_reason(r, "Config migrated from schema %u to %u", schema, current);
  } else {
    r.status = LoadStatus::Loaded;
    std::snprintf(r.reason, sizeof r.reason, "Config loaded");
  }
  r.warn = r.defaulted > 0;
  if (r.warn) {
    std::snprintf(r.reason, sizeof r.reason, "%u stored settings invalid, defaults used",
                  static_cast<unsigned>(r.defaulted));
  }
  return r;
}

// ---------------------------------------------------------------------------------------

ConfigStore::ConfigStore(Backend& backend, Config& cfg, const Migration* steps, size_t n_steps)
    : be_(backend),
      cfg_(cfg),
      steps_(steps),
      n_steps_(n_steps),
      saved_rev_(cfg.revision()),
      seen_rev_(cfg.revision()) {}

LoadReport ConfigStore::load(uint32_t mono_ms) {
  static uint8_t buf[kMaxConfigBlob];  // the store task's only buffer; not reentrant
  size_t         len = 0;
  bool           got = be_.read(kKey, buf, sizeof buf, &len);
  LoadReport     r;
  // A record that's there and fits but didn't arrive is an error too.
  const bool failed = !got && len != 0 && (len == Backend::kReadError || len <= sizeof buf);
  if (failed) {
    r        = decode_config(nullptr, 0, cfg_, steps_, n_steps_);
    r.status = LoadStatus::ReadError;
    r.warn   = true;
    std::snprintf(r.reason, sizeof r.reason, "Settings unreadable: defaults until a restart");
  } else if (!got && len > sizeof buf) {
    r = decode_config(buf, 1, cfg_, steps_, n_steps_);  // too large: unreadable
  } else {
    r = decode_config(got ? buf : nullptr, got ? len : 0, cfg_, steps_, n_steps_);
  }
  seen_rev_ = cfg_.revision();
  pending_  = false;
  if (r.status == LoadStatus::Loaded && !r.warn) {
    saved_rev_ = seen_rev_;
  } else if (r.status == LoadStatus::FirstBoot || r.status == LoadStatus::ReadError) {
    saved_rev_ = seen_rev_;  // defaults need no write until something changes
  } else {
    saved_rev_      = seen_rev_ - 1;  // rewrite in the current schema
    pending_        = true;
    first_dirty_ms_ = mono_ms;
    last_change_ms_ = mono_ms;
  }
  if (r.warn) {
    LOG_W(kTag, "config %s schema=%u defaulted=%u: %s", wire(r.status), r.stored_schema,
          static_cast<unsigned>(r.defaulted), r.reason);
  } else {
    LOG_I(kTag, "config %s schema=%u", wire(r.status), r.stored_schema);
  }
  return r;
}

void ConfigStore::leaveStored() {
  saved_rev_ = seen_rev_ = cfg_.revision();
  pending_   = false;
}

void ConfigStore::service(uint32_t mono_ms) {
  if (cfg_.revision() != seen_rev_) {
    seen_rev_       = cfg_.revision();
    last_change_ms_ = mono_ms;
    if (!pending_) {
      pending_        = true;
      first_dirty_ms_ = mono_ms;
    }
  }
  if (!dirty()) {
    pending_ = false;
    return;
  }
  if (!pending_) {
    pending_        = true;
    first_dirty_ms_ = mono_ms;
    last_change_ms_ = mono_ms;
  }
  const bool settled  = mono_ms - last_change_ms_ >= kSettleMs;
  const bool overdue  = mono_ms - first_dirty_ms_ >= kMaxDelayMs;
  const bool interval = !committed_once_ || mono_ms - last_commit_ms_ >= kMinIntervalMs;
  if ((settled || overdue) && interval) commit(mono_ms);
}

bool ConfigStore::flush(uint32_t mono_ms) {
  if (!dirty()) return true;
  return commit(mono_ms);
}

bool ConfigStore::commit(uint32_t mono_ms) {
  static uint8_t buf[kMaxConfigBlob];
  uint32_t       rev = cfg_.revision();
  size_t         len = encode_config(cfg_, buf, sizeof buf);
  bool           ok  = len > 0 && be_.write(kKey, buf, len);
  last_commit_ms_    = mono_ms;  // a failed write also waits out the interval
  committed_once_    = true;
  if (ok) {
    saved_rev_ = rev;
    pending_   = false;
    ++commits_;
    LOG_I(kTag, "config committed bytes=%u", static_cast<unsigned>(len));
  } else {
    ++failures_;
    LOG_E(kTag, "config commit failed bytes=%u", static_cast<unsigned>(len));
  }
  return ok;
}

// ---------------------------------------------------------------------------------------

bool latch_index(alerts::AlertId id, size_t* out) {
  for (size_t i = 0; i < kLatchCount; ++i) {
    if (kLatchAlerts[i] != id) continue;
    *out = i;
    return true;
  }
  return false;
}

LatchLoad LatchStore::load() {
  uint8_t buf[kLatchLen];
  size_t  len = 0;
  mask_ = owed_mask_ = 0;
  unsaved_          = false;
  std::memset(raised_, 0, sizeof raised_);
  if (!be_.read(kKey, buf, sizeof buf, &len)) {
    if (len == 0) {
      LOG_I(kTag, "latch none stored");
      return LatchLoad::Empty;
    }
  } else {
    const size_t n = len > 4 && buf[4] == 1 ? kLatchCountV1 : kLatchCount;
    if (len == latch_len(n) && std::memcmp(buf, kMagicLatch, 4) == 0 &&
        (buf[4] == 1 || buf[4] == kLatchVersion) && get32(buf + len - 4) == crc32(buf, len - 4) &&
        (buf[5] >> n) == 0) {
      mask_ = buf[5];
      for (size_t i = 0; i < n; ++i) {
        raised_[i] = (mask_ >> i) & 1 ? static_cast<int64_t>(get64(buf + 6 + 8 * i)) : 0;
      }
      LOG_I(kTag, "latch loaded mask=0x%02x", mask_);
      return LatchLoad::Loaded;
    }
  }
  // Present but unreadable, or nothing can be said about it: fail closed (FR-UV7).
  mask_ = (1u << kLatchCount) - 1;
  if (len == Backend::kReadError) {
    unsaved_   = true;
    owed_mask_ = mask_;
    LOG_E(kTag, "latch read error: every latch set");
    return LatchLoad::Corrupt;
  }
  LOG_E(kTag, "latch record unreadable len=%u: every latch set", static_cast<unsigned>(len));
  return LatchLoad::Corrupt;
}

bool LatchStore::write() {
  uint8_t buf[kLatchLen];
  std::memcpy(buf, kMagicLatch, 4);
  buf[4] = kLatchVersion;
  buf[5] = mask_;
  for (size_t i = 0; i < kLatchCount; ++i) put64(buf + 6 + 8 * i, static_cast<uint64_t>(raised_[i]));
  put32(buf + kLatchLen - 4, crc32(buf, kLatchLen - 4));
  if (be_.write(kKey, buf, sizeof buf)) {
    if (unsaved_) LOG_I(kTag, "latch saved after a failure mask=0x%02x", mask_);
    owed_mask_ = 0;
    unsaved_   = false;
    return true;
  }
  unsaved_ = true;
  ++write_failures_;
  LOG_E(kTag, "latch write failed mask=0x%02x", mask_);
  return false;
}

bool LatchStore::set(alerts::AlertId id, int64_t raised_unix_s) {
  size_t i;
  if (!latch_index(id, &i)) return false;
  if ((mask_ >> i) & 1) return !unsaved_;
  mask_ |= static_cast<uint8_t>(1u << i);
  owed_mask_ |= static_cast<uint8_t>(1u << i);
  raised_[i] = raised_unix_s;
  return write();
}

bool LatchStore::clear(alerts::AlertId id) {
  size_t i;
  if (!latch_index(id, &i)) return false;
  if (!((mask_ >> i) & 1)) return !unsaved_;
  mask_ &= static_cast<uint8_t>(~(1u << i));
  owed_mask_ &= static_cast<uint8_t>(~(1u << i));
  raised_[i] = 0;
  return write();
}

bool LatchStore::isSet(alerts::AlertId id) const {
  size_t i;
  return latch_index(id, &i) && ((mask_ >> i) & 1);
}

int64_t LatchStore::raisedUnix(alerts::AlertId id) const {
  size_t i;
  return latch_index(id, &i) && ((mask_ >> i) & 1) ? raised_[i] : 0;
}

}  // namespace aqualink::storage

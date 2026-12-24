// SPDX-License-Identifier: MIT
//
// State and event payloads (contract §1.2, §3.1-§3.4, §3.9). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// Each builder writes one JSON object into `out` and returns its length, or 0 if it didn't
// fit. With `compare` set it leaves out `ts`, `uptime_s` and any field whose change alone
// doesn't publish (`lamp_h`, §3.2), so the result is the "on change" key (§1.4).
//
// `state/health` keeps to its §1.2 limit of 2048 bytes: it carries as many alert records
// as fit, most severe first, and `alert_count` stays the true count.

#pragma once

#include <cstddef>
#include <cstdint>

#include "comms/away.h"
#include "comms/modbus.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "storage/events.h"

namespace aqualink::comms {

inline constexpr size_t kStateMaxBytes   = 1024;  // §1.2
inline constexpr size_t kLargeStateMaxBytes = 2048;  // §1.2, state/health and state/config
inline constexpr size_t kHealthMaxAlerts = 16;    // §3.1

using clock::iso8601;

// FR-DX7: internal RAM, in bytes.
struct Memory {
  uint32_t free_b;
  uint32_t min_free_b;       // since boot
  uint32_t largest_block_b;
};

struct DeviceInfo {
  const char* fw;             // "0.1.0+g1a2b3c4"
  uint16_t    config_schema;
  int32_t     wifi_rssi;      // dBm; INT32_MIN for null
  const char* ip;             // "" for null
  Memory      memory;
};

struct HealthAlerts {
  size_t             count;  // listed, the true count
  alerts::AlertRecord recs[kHealthMaxAlerts];
};

struct AwayView {
  int8_t  reported;   // -1 null, 0 home, 1 away
  bool    effective;  // true = away
  int64_t age_s;      // -1 null
  int8_t  ha_online;  // -1 null
};

size_t build_uv(const controller::Snapshot& s, char* out, size_t cap, bool compare);
size_t build_valve(const controller::Snapshot& s, char* out, size_t cap, bool compare);
size_t build_pump(const controller::Snapshot& s, char* out, size_t cap, bool compare);
// §3.13 `state/system` (FW-27).
size_t build_system(const controller::Snapshot& s, char* out, size_t cap, bool compare);
// §3.12 `state/spare` (FW-26).
size_t build_spare(const controller::Snapshot& s, char* out, size_t cap, bool compare);
// §3.5 `state/pressure`, published only while `pressure` measures, and §3.7 `state/anomaly`, while
// `pressure` or `droplet` does. pressure::PublishGate decides when the first goes out, so it has no compare body.
size_t build_pressure(const controller::Snapshot& s, char* out, size_t cap);
size_t build_anomaly(const controller::Snapshot& s, char* out, size_t cap, bool compare);
// §3.6 `state/power` and §3.6a `state/temperature`, published only while their features measure. A
// compare body rounds each reading to about its deadband.
size_t build_power(const controller::Snapshot& s, char* out, size_t cap, bool compare);
size_t build_temperature(const controller::Snapshot& s, char* out, size_t cap, bool compare);
size_t build_health(const controller::Snapshot& s, const HealthAlerts& a, const AwayView& away,
                    const DeviceInfo& dev, char* out, size_t cap, bool compare);

// §3.8 `state/config`: every tunable, from `values` indexed by config::Key. NaN publishes null.
size_t build_config(const double* values, clock::Now now, char* out, size_t cap);

// §3.10 `diag/raw` (FR-DX2, task FW-10): the last poll's registers, volts (0–10 V range,
// mV), the FR-P2 ratios AI1/AI3 and AI2/AI3, the age of the stalest new sample on AI1–AI3,
// and the failed-read count. Numbers are null before the first good read.
size_t build_diag_raw(const modbus::View& v, uint32_t mono_s, int64_t unix_s, char* out,
                      size_t cap);

// §3.9. `payload` is cut to 64 bytes; `reason` "" publishes null.
size_t build_event(const char* rel_topic, const uint8_t* payload, size_t len, const char* result,
                   const char* reason, clock::Now now, char* out, size_t cap);

// §3.11 `event/outage` (FR-A2): what happened while the broker was out of reach. Lists as many
// of the alerts raised as fit, in catalog order.
size_t build_outage(const storage::OutageSummary& o, clock::Now now, char* out, size_t cap);

}  // namespace aqualink::comms

// SPDX-License-Identifier: MIT
//
// HA device-based MQTT Discovery (contract §6). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// One retained message at `homeassistant/device/<device_id>/config` with every component of
// §6.2 that the firmware feeds. A feature's components are offered only while it isn't `off`,
// and a spare relay's or input's only while it's enabled;
// otherwise each is sent as its platform alone, which removes it from HA (§6.1). Every latched-fault entity is read-only (FR-M3): no component writes
// anything that could clear a latch. Templates return None for a null field, so HA shows
// unknown rather than off.

#pragma once

#include <cstddef>

#include "config/config.h"

namespace aqualink::comms {

// With every feature and spare on: 37.2 KB for the default device ID, 44.4 KB for the longest. The
// buffer is static, and the MQTT client needs a block as large as the payload to send it.
inline constexpr size_t kDiscoveryMaxBytes = 49152;

// Writes the payload. `features` is indexed by config::Feature and `spares`, the enables,
// by config::Spare. Returns its length, or 0 if it didn't fit.
size_t build_discovery(const char* device_id, const char* fw, const config::FeatureMode* features,
                       const bool* spares, char* out, size_t cap);

}  // namespace aqualink::comms

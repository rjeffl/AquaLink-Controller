// SPDX-License-Identifier: MIT
//
// HA device-based MQTT Discovery (contract §6). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// One retained message per group of entities, at `homeassistant/device/<device_id>/<group>/config`,
// with every component of §6.2. A feature's components are offered only while it isn't `off`, and a
// spare relay's or input's only while it's enabled; otherwise each is sent as its platform alone, which
// removes it from HA (§6.1). Every latched-fault entity is read-only (FR-M3): no component writes
// anything that could clear a latch. Templates return None for a null field, so HA shows
// unknown rather than off.
//
// comms/discovery_run says when each goes out, and how entities leave the single message that
// firmware before FW-33 sent (§6.1a).

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"

namespace aqualink::comms {

// Part of each topic: never rename one, and never move an entity to another (§6.1).
enum class Group : uint8_t {
  System, Water, Settings, Pressure, Pump, Mains, Droplet, Temperature, Count
};
inline constexpr size_t kGroupCount = static_cast<size_t>(Group::Count);
const char* wire(Group g);  // the topic's <group>

// The limit for one message, terminator included. The buffer is static, and the MQTT client needs a
// block as large as the payload to send it.
inline constexpr size_t kDiscoveryMaxBytes = 16384;

// Unloads HA's entities from the topic it arrives on, and keeps their registry entries (§6.1a).
inline constexpr char kMigrateMarker[] = "{\"migrate_discovery\": true}";

// False if it didn't fit.
bool discovery_topic(Group g, const char* device_id, char* out, size_t cap);
bool marker_topic(const char* device_id, char* out, size_t cap);  // the old single message's

// Writes one group's payload. `features` is indexed by config::Feature and `spares`, the enables,
// by config::Spare. Returns its length, or 0 if it didn't fit.
size_t build_discovery(Group group, const char* device_id, const char* fw,
                       const config::FeatureMode* features, const bool* spares, char* out,
                       size_t cap);

}  // namespace aqualink::comms

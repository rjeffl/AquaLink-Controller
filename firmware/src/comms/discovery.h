// SPDX-License-Identifier: MIT
//
// HA device-based MQTT Discovery (contract §6). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// One retained message at `homeassistant/device/<device_id>/config` with every Phase 1A
// component of §6.2. Every latched-fault entity is read-only (FR-M3): no component writes
// anything that could clear a latch. Templates return None for a null field, so HA shows
// unknown rather than off.

#pragma once

#include <cstddef>

namespace aqualink::comms {

inline constexpr size_t kDiscoveryMaxBytes = 12288;

// Number of components built, for tests.
size_t discovery_component_count();

// Writes the payload. Returns its length, or 0 if it didn't fit.
size_t build_discovery(const char* device_id, const char* fw, char* out, size_t cap);

}  // namespace aqualink::comms

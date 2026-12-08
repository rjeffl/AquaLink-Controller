// SPDX-License-Identifier: MIT
//
// When a state topic publishes (contract §1.4). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// On change (the compare body's hash moved), at most 2 per second per topic, and every
// 60 s regardless. The comms task re-evaluates with the newest snapshot each pass, so a
// change held by the rate limit goes out with the newest value, not a stale one.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::comms {

inline constexpr uint32_t kMinIntervalMs = 500;
inline constexpr uint32_t kHeartbeatMs   = 60000;

uint32_t fnv1a(const char* data, size_t len);

class TopicGate {
 public:
  // True if the topic should publish now. `force`: HA birth or a new connection.
  bool due(uint32_t hash, uint32_t now_ms, bool force) const;
  void sent(uint32_t hash, uint32_t now_ms);
  void reset() { have_ = false; }

 private:
  bool     have_    = false;
  uint32_t hash_    = 0;
  uint32_t last_ms_ = 0;
};

}  // namespace aqualink::comms

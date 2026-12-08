// SPDX-License-Identifier: MIT
//
// State topic publish gate (contract §1.4). Task FW-07. Arduino-free.

#include "comms/publish_gate.h"

namespace aqualink::comms {

uint32_t fnv1a(const char* data, size_t len) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<uint8_t>(data[i]);
    h *= 16777619u;
  }
  return h;
}

bool TopicGate::due(uint32_t hash, uint32_t now_ms, bool force) const {
  if (force || !have_) return true;
  const uint32_t since = now_ms - last_ms_;
  if (since >= kHeartbeatMs) return true;
  return hash != hash_ && since >= kMinIntervalMs;
}

void TopicGate::sent(uint32_t hash, uint32_t now_ms) {
  have_    = true;
  hash_    = hash;
  last_ms_ = now_ms;
}

}  // namespace aqualink::comms

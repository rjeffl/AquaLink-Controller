// SPDX-License-Identifier: MIT
//
// When each Discovery message goes out (contract §6.1, §6.1a). Task FW-33.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// One message at a time: the next waits for the broker's acknowledgment, because the MQTT client
// keeps its own copy of each until then. On a new connection the marker goes first, to the old
// single topic, and the groups kMarkerGapMs after its acknowledgment: HA unloads the entities in the
// background, and refuses a group's while the old ones are still loaded.

#pragma once

#include <cstddef>
#include <cstdint>

#include "comms/discovery.h"

namespace aqualink::comms {

inline constexpr uint32_t kMarkerGapMs      = 5000;
inline constexpr uint32_t kDiscoveryRetryMs = 10000;  // after a publish the client refused

class DiscoveryRun {
 public:
  enum class Step : uint8_t { None, Marker, Group };

  // A new connection: the marker, then every group. Drops whatever was under way.
  void connected();
  // Every group again: HA birth, or a feature setting or a spare's enable changed. Starts over
  // after the message under way, so that none is skipped or built from the old settings.
  void request();

  // What to publish now. Call sent() with the packet ID the client gave, 0 if it refused.
  Step  next(uint32_t now_ms) const;
  Group group() const { return static_cast<Group>(at_); }
  void  sent(uint16_t packet, uint32_t now_ms);
  void  acked(uint16_t packet, uint32_t now_ms);
  // True once, when the last group has been acknowledged.
  bool  finished();

 private:
  enum class State : uint8_t { Idle, Marker, Gap, Group };
  State    state_    = State::Idle;
  uint8_t  at_       = 0;
  uint16_t packet_   = 0;  // waiting for this acknowledgment
  bool     again_    = false;
  bool     finished_ = false;
  bool     holding_  = false;  // until `not_before_`
  uint32_t not_before_ = 0;
};

}  // namespace aqualink::comms

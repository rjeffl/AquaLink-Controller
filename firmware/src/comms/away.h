// SPDX-License-Identifier: MIT
//
// Home/away as firmware sees it (FR-HA1, FR-HA2; contract §4.3). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// Effective `away` needs all three: a `cmd/away` since boot, the last one within
// `away_stale_s` on the monotonic clock, and the last `homeassistant/status` `online`.
// Anything less is `home`. Away enables only passive behavior: logic/leaks reads it, and
// nothing else does.

#pragma once

#include <cstdint>

namespace aqualink::comms {

class AwayTracker {
 public:
  // A valid `cmd/away`. True if the reported value changed (a heartbeat returns false).
  bool onAway(bool away, uint32_t mono_s);
  void onHaStatus(bool online) { ha_online_ = online ? 1 : 0; }
  // A new broker session: `ha_online` is null until homeassistant/status arrives again.
  void onConnect() { ha_online_ = -1; }

  int8_t  reported() const { return reported_; }   // -1 null, 0 home, 1 away
  int8_t  haOnline() const { return ha_online_; }   // -1 null, 0, 1
  int64_t ageS(uint32_t mono_s) const;              // -1 for null
  bool    effectiveAway(uint32_t mono_s, uint32_t stale_s) const;

 private:
  int8_t   reported_  = -1;
  int8_t   ha_online_ = -1;
  uint32_t last_s_    = 0;
};

}  // namespace aqualink::comms

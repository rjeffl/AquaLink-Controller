// SPDX-License-Identifier: MIT
//
// Home/away staleness (FR-HA2). Task FW-07. Arduino-free.

#include "comms/away.h"

namespace aqualink::comms {

bool AwayTracker::onAway(bool away, uint32_t mono_s) {
  const int8_t v       = away ? 1 : 0;
  const bool   changed = reported_ != v;
  reported_            = v;
  last_s_              = mono_s;
  return changed;
}

int64_t AwayTracker::ageS(uint32_t mono_s) const {
  return reported_ < 0 ? -1 : static_cast<int64_t>(mono_s - last_s_);
}

bool AwayTracker::effectiveAway(uint32_t mono_s, uint32_t stale_s) const {
  return reported_ == 1 && ha_online_ == 1 && mono_s - last_s_ <= stale_s;
}

}  // namespace aqualink::comms

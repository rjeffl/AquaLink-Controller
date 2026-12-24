// SPDX-License-Identifier: MIT
//
// Discovery pacing (contract §6.1, §6.1a). Task FW-33. Arduino-free.

#include "comms/discovery_run.h"

namespace aqualink::comms {

void DiscoveryRun::connected() {
  *this  = DiscoveryRun{};
  state_ = State::Marker;
}

void DiscoveryRun::request() {
  finished_ = false;
  if (state_ == State::Idle) {
    state_ = State::Group;
    at_    = 0;
  } else if (state_ == State::Group) {
    if (packet_ != 0) {
      again_ = true;
    } else {
      at_ = 0;
    }
  }
  // Marker and Gap: every group is still to come.
}

DiscoveryRun::Step DiscoveryRun::next(uint32_t now_ms) const {
  if (state_ == State::Idle || packet_ != 0) return Step::None;
  if (holding_ && static_cast<int32_t>(now_ms - not_before_) < 0) return Step::None;
  return state_ == State::Marker ? Step::Marker : Step::Group;
}

void DiscoveryRun::sent(uint16_t packet, uint32_t now_ms) {
  if (state_ == State::Gap) state_ = State::Group;
  packet_  = packet;
  holding_ = packet == 0;
  if (holding_) not_before_ = now_ms + kDiscoveryRetryMs;
}

void DiscoveryRun::acked(uint16_t packet, uint32_t now_ms) {
  if (packet == 0 || packet != packet_) return;
  packet_ = 0;
  if (state_ == State::Marker) {
    state_      = State::Gap;
    at_         = 0;
    holding_    = true;
    not_before_ = now_ms + kMarkerGapMs;
    return;
  }
  if (again_) {
    again_ = false;
    at_    = 0;
  } else if (++at_ >= kGroupCount) {
    at_       = 0;
    state_    = State::Idle;
    finished_ = true;
  }
}

bool DiscoveryRun::finished() {
  const bool f = finished_;
  finished_    = false;
  return f;
}

}  // namespace aqualink::comms

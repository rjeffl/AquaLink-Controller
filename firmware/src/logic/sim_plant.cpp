// SPDX-License-Identifier: MIT
//
// Simulated plant (FR-DX1). Task FW-06. Arduino-free.

#include "logic/sim_plant.h"

#include "logic/controller.h"

namespace aqualink::sim {

uint8_t Plant::inputs(const interlock::Outputs& o, uint32_t mono_s) {
  if (o.uv_power && !uv_was_on_) uv_on_at_ = mono_s;
  uv_was_on_ = o.uv_power;

  uint8_t raw = 0;
  if (mains) raw |= controller::kDiMains;
  if (!fuse_ok) {
    // Dead branch: DI 1, DI 2, DI 4 and DI 5 are all unpowered.
    return raw;
  }
  raw |= controller::kDiBranch;
  if (pump) raw |= controller::kDiPump;
  const bool ready = o.uv_power && lamp_ok && mono_s - uv_on_at_ >= warm_s;
  if (!ready && !nc_open) raw |= controller::kDiNotReady;  // NC closed: not ready
  if (o.valve_relay && (ready || contact_stuck) && valve_wire_ok) raw |= controller::kDiV12;
  return raw;
}

}  // namespace aqualink::sim

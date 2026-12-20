// SPDX-License-Identifier: MIT
//
// Spare relays and inputs (FR-A9, FR-DI4). Task FW-26. Arduino-free. SAFETY-CRITICAL: read the
// header before changing anything here.

#include "logic/spare_io.h"

namespace aqualink::spare {

using config::Spare;

uint8_t relay_bit(Spare s) {
  switch (s) {
    case Spare::Relay2: return 0x02;
    case Spare::Relay3: return 0x04;
    case Spare::Relay4: return 0x08;
    default:            return 0;
  }
}

uint8_t input_bit(Spare s) {
  switch (s) {
    case Spare::Input6: return 0x20;
    case Spare::Input7: return 0x40;
    case Spare::Input8: return 0x80;
    default:            return 0;
  }
}

uint8_t Relays::enabled() const {
  uint8_t m = 0;
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    const auto s = static_cast<Spare>(i);
    if (cfg_.spareEnabled(s)) m |= relay_bit(s);
  }
  return m;
}

void Relays::begin(uint8_t held) { on_ = held & enabled(); }

void Relays::enforce() { on_ &= enabled(); }

interlock::CmdResult Relays::command(Spare relay, bool on) {
  using interlock::Result;
  const uint8_t bit = relay_bit(relay);
  if (bit == 0) return {Result::Rejected, "unknown_value"};
  if (!cfg_.spareEnabled(relay)) return {Result::Rejected, "disabled"};
  if (((on_ & bit) != 0) == on) return {Result::Ignored, ""};
  on_ = static_cast<uint8_t>(on ? on_ | bit : on_ & ~bit);
  return {Result::Accepted, ""};
}

}  // namespace aqualink::spare

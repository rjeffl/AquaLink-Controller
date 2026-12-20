// SPDX-License-Identifier: MIT
//
// Spare relays K2-K4 and spare inputs DI 6-8 (FR-A9, FR-DI4, D36; contract §3.12, §4.2a).
// Task FW-26. SAFETY-CRITICAL: K2-K4 share one output register with K1, the valve relay.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// - **Nothing here can name K1 or the AC relay.** A command carries a config::Spare, which has
//   no value for either, and dc_mask() takes K1's bit from the interlock alone.
// - **Nothing here reaches the interlock or a feature.** The inputs are only published.
// - **Each is enabled by a local setting,** default off. A disabled relay is off and refuses
//   commands; enabling it again doesn't bring its old state back.
// - A relay keeps its state while the link is down. logic/warm_reset carries it through a reset.

#pragma once

#include <cstdint>

#include "config/config.h"
#include "logic/interlock.h"

namespace aqualink::spare {

// Bits in the relay expander's output register and latch: bit n is K(n+1).
inline constexpr uint8_t kValveBit  = 0x01;  // K1 (FR-V1)
inline constexpr uint8_t kRelayBits = 0x0E;  // K2-K4

// The register bit of a spare relay; 0 for an input or anything out of range.
uint8_t relay_bit(config::Spare s);
// The bit of a spare input in the raw and debounced bytes; 0 for a relay.
uint8_t input_bit(config::Spare s);

// The whole register. K1's bit is `valve_relay`, whatever `spares` holds.
constexpr uint8_t dc_mask(bool valve_relay, uint8_t spares) {
  return static_cast<uint8_t>((valve_relay ? kValveBit : 0) | (spares & kRelayBits));
}

class Relays {
 public:
  explicit Relays(const config::Config& cfg) : cfg_(cfg) {}

  // Boot: the relays a warm reset held (FR-A8). One that's disabled now goes off.
  void begin(uint8_t held);
  // Contract §4.2a: accepted, ignored if already so, or rejected `disabled`.
  interlock::CmdResult command(config::Spare relay, bool on);
  // Forgets the state of a relay that's been disabled. After a settings change, and each tick.
  void enforce();
  void allOff() { on_ = 0; }
  // Register bits of the relays that are on. Never a disabled one, and never K1.
  uint8_t on() const { return on_ & enabled(); }

 private:
  uint8_t enabled() const;

  const config::Config& cfg_;
  uint8_t               on_ = 0;
};

}  // namespace aqualink::spare

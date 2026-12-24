// SPDX-License-Identifier: MIT
//
// Inbound MQTT command validation (FR-A5; contract §4, §4.7). Task FW-07.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// validate() runs §4.7 steps 1-6, except the cross-key rules, and never applies anything.
// What passes goes to the logic task, which runs those and step 7 (control mode, interlock,
// safety ack) and gives the final result. `cmd/config` reaches only the tunable table
// (contract §4.6): an operating setting has no key there, and goes by `cmd/setting`. A topic or action from a later phase is `rejected`
// with `unknown_value` until that phase ships (§4.7).
//
// No action here clears a safety latch, and none ever will (§4.4). `ack` of a safety
// alert parses; the registry refuses it with `requires_panel`.

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"

namespace aqualink::comms {

inline constexpr size_t kCmdMaxBytes    = 512;   // §1.2
inline constexpr size_t kConfigMaxBytes = 1024;  // §1.2, cmd/config (1B)

enum class Action : uint8_t {
  None,          // rejected
  Uv,            // arg: interlock::UvCmd
  Valve,         // arg: interlock::ValveCmd
  Away,          // arg: 1 away, 0 home
  Ack,           // alert
  AckInfoAlerts,
  LampReplaced,
  SpareRelay,    // spare; arg: 1 on, 0 off
  Config,        // the changes are in the ConfigSet
  System,        // arg: interlock::SystemCmd
  Setting,       // setting
  Hydrant,       // arg: 1 on, 0 off
  FilterReplaced,
  ResetBaseline,  // arg: controller::Baseline
};

// A whole `cmd/config` message: every value already checked against its type and range.
struct ConfigSet {
  size_t         n = 0;
  config::Change changes[config::kKeyCount] = {};
};

struct Inbound {
  Action          action = Action::None;
  uint8_t         arg    = 0;
  alerts::AlertId alert  = alerts::AlertId::Count;
  config::Spare   spare  = config::Spare::Count;
  config::SettingChange setting{};  // Setting
  const char*     code   = "";  // when action is None, a §4.7 code
  const char*     key    = "";  // the `cmd/config` key at fault, if one the firmware knows
};

// `rel_topic` is relative to the base, such as "cmd/uv". `set` receives a `cmd/config`
// message's changes; it's only meaningful when the action is Config. `retained` is the message's
// own flag: `cmd/system` and `cmd/setting` are refused with it (§4.7), since the broker would
// repeat them at every connect.
Inbound validate(const char* rel_topic, const uint8_t* payload, size_t len, bool retained,
                 ConfigSet* set);

}  // namespace aqualink::comms

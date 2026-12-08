// SPDX-License-Identifier: MIT
//
// Line commands for the USB serial console, until FW-19's network console. Task FW-06.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// No command clears a safety latch, and none ever will (FR-A6, FR-UI3): there is no such
// kind below, and the panel clear travels on a queue only the ui task writes. Commands:
//   help | status | reboot
//   uv on|off|auto            valve open|closed|auto      (contract §4.1, §4.2)
//   lamp replaced             ack <alert_id> | ack all    (contract §4.4)
//   control manual|auto confirm                           (contract §4.0, confirm-guarded)
//   net wifi <ssid> [<password>]                          (contract §1.5: local only)
//   net mqtt <host> <port> <user> [<password>]
//   net show                                              (never prints a password)
//   sim lamp good|bad   sim fuse ok|blown   sim wire ok|cut   sim nc ok|open
//   sim pump on|off     sim mains on|off                  (stamplc_sim build only)

#pragma once

#include <cstdint>

#include "logic/alerts.h"

namespace aqualink::console {

enum class Kind : uint8_t {
  None,     // empty line
  Unknown,  // not a command, or bad arguments
  Help, Status, Reboot,
  Uv, Valve, LampReplaced, Ack, AckAll, Control, Sim,
  NetWifi, NetMqtt, NetShow,
};

enum class SimKnob : uint8_t { Lamp, Fuse, Wire, Nc, Pump, Mains };

struct Command {
  Kind            kind  = Kind::None;
  uint8_t         arg   = 0;     // Uv: interlock::UvCmd; Valve: interlock::ValveCmd;
                                 // Control: config::ControlMode; Sim: the knob's new value (1/0)
  SimKnob         knob  = SimKnob::Lamp;
  alerts::AlertId alert = alerts::AlertId::Count;
  // NetWifi: s1 ssid, s2 password. NetMqtt: s1 host, s2 user, s3 password, port.
  char            s1[65] = {};
  char            s2[65] = {};
  char            s3[65] = {};
  uint16_t        port   = 0;
};

// Parses one line, without its newline. Case-sensitive, single spaces or more between words.
Command parse(const char* line);

}  // namespace aqualink::console

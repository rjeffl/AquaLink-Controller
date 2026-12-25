// SPDX-License-Identifier: MIT
//
// Line commands for the USB serial console and the network console (FR-DX6). Tasks FW-06
// and FW-19.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// No command clears a safety latch, and none ever will (FR-A6, FR-UI3): there is no such
// kind below, and the panel clear travels on a queue only the ui task writes.
//
// Changes that can't be undone at a glance end in the word `confirm`, as the panel asks for
// a second press (FR-DX6). Commands:
//   help | status | reboot | quit
//   system on|off                                         (contract §4.2b)
//   uv on|off|auto            valve open|closed|auto      (contract §4.1, §4.2)
//   lamp replaced             ack <alert_id> | ack all    (contract §4.4)
//   control manual|auto confirm                           (contract §4.0)
//   reset uv off|hold confirm | reset valve close|reopen|hold confirm | reset show  (FR-A8)
//   feature show | feature <name> off|observe|on confirm                       (FR-C8)
//   alert show | alert <alert_id> log_only|notify|default confirm              (FR-C8)
//   spare show | spare <relay2..relay4|input6..input8> enable|disable confirm  (FR-A9, FR-DI4)
//   memory show                                           (FR-DX7)
//   data reset confirm                                    (FR-C9: bench data, never a latch)
//   net wifi <ssid> [<password>] confirm                  (contract §1.5: local only)
//   net mqtt <host> <port> <user> [<password>] confirm
//   net show                                              (never prints a password)
//   device id <id> confirm                                (contract §1.1)
//   console password <password> confirm                   (FR-DX6, FR-C5)
//   cal p1|p2 <volts>:<psi> ... confirm | cal p1|p2 clear confirm | cal show  (FR-C3)
//   cal tank|uv_chamber|pipe_air <r1 ohm> <r2 ohm> [<offset F>] confirm            (FR-C7)
//   cal tank|uv_chamber|pipe_air clear confirm
//     volts: the output scaled to a 5.000 V supply, 5 x output / supply (sensors/pressure.h)
//   pressure show                                         (FW-12: the volts to enter in `cal`)
//   droplet prefix <prefix> confirm                       (FR-FL1)
//   pump gain <v_per_a> confirm                           (FR-WP1: the CT's volts per amp)
//   droplet|pump|mains|temperature|leaks|capture show      (FW-33: what each module has)
//   capture start [<seconds>] | capture stop | capture list                    (FR-DX3)
//   capture get <id>                                      (CSV; scripts/capture_get.py)
//   capture delete <id>|all confirm
//   commission pump|drawdown|decay                        (FR-C4: what it has recorded)
//   commission pump|drawdown|decay start confirm          (record it afresh)
//   log on|off                log level error|warn|info|debug|trace   (FR-DX5)
//   log show [<n>|all]       events show [<n>|all]       storage status  (FR-A2, FR-DX5)
//   ota begin <size> <signature hex> confirm | ota status          (FR-C5, network only)
//   modbus show | modbus commission <current baud> confirm            (FR-DX2, PRD §6.2)
//   sim lamp good|bad   sim fuse ok|blown   sim wire ok|cut   sim nc ok|open
//   sim pump on|off     sim mains on|off   sim contact ok|stuck                  (stamplc_sim build only)

#pragma once

#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"

namespace aqualink::console {

enum class Kind : uint8_t {
  None,     // empty line
  Unknown,  // not a command, or bad arguments
  Help, Status, Reboot,
  Uv, Valve, LampReplaced, Ack, AckAll, Control, Sim,
  NetWifi, NetMqtt, NetShow,
  // FW-19
  Quit, LogStream, LogLevel, DeviceId, ConsolePass, CalSet, CalClear, CalShow,
  OtaBegin, OtaStatus,
  // FW-10
  ModbusShow, ModbusCommission,
  // FW-11
  LogShow, EventsShow, StorageStatus,
  // FW-23
  ResetUv, ResetValve, ResetShow,
  // FW-25
  FeatureSet, FeatureShow, AlertSet, AlertShow, MemoryShow, DataReset,
  // FW-26
  SpareSet, SpareShow,
  // FW-12
  PressureShow,
  // FW-27
  System,
  // FW-33
  DropletShow, PumpShow, MainsShow, TemperatureShow, LeaksShow, CaptureShow,
  // FW-24
  TempCalSet, TempCalClear,
  // FW-13
  DropletPrefix,
  // FW-14
  PumpGain,
  // FW-17
  CaptureStart, CaptureStop, CaptureList, CaptureGet, CaptureDelete, CommissionShow, CommissionStart,
};

inline constexpr uint32_t kShowDefault = 50;  // entries, for `show` with no count

enum class SimKnob : uint8_t { Lamp, Fuse, Wire, Nc, Pump, Mains, Contact };

struct Command {
  Kind            kind  = Kind::None;
  uint8_t         arg   = 0;     // Uv: interlock::UvCmd; Valve: interlock::ValveCmd;
                                 // System: interlock::SystemCmd;
                                 // Control: config::ControlMode; Sim: the knob's new value (1/0);
                                 // ResetUv: config::UvReset; ResetValve: config::ValveReset;
                                 // FeatureSet: config::FeatureMode;
                                 // SpareSet: 1 enable, 0 disable;
                                 // AlertSet: config::AlertNotify (and `alert`);
                                 // CommissionShow, CommissionStart: commission::Hook;
                                 // LogStream: 1/0; LogLevel: log::Level; CalSet/CalClear: channel
  config::Feature feature = config::Feature::Count;  // FeatureSet
  config::Spare   spare = config::Spare::Count;      // SpareSet
  SimKnob         knob  = SimKnob::Lamp;
  alerts::AlertId alert = alerts::AlertId::Count;
  float           value = 0;  // PumpGain
  // NetWifi: s1 ssid, s2 password. NetMqtt: s1 host, s2 user, s3 password, port.
  // DeviceId, DropletPrefix, ConsolePass: s1.
  char            s1[65] = {};
  char            s2[65] = {};
  char            s3[65] = {};
  uint16_t        port   = 0;
  config::ChannelCal cal{};    // CalSet
  config::ProbeCal   probe{};  // TempCalSet; arg is the probe, as for TempCalClear
  uint32_t        size   = 0;  // OtaBegin: image bytes; ModbusCommission: baud;
                               // LogShow, EventsShow: entries, 0 = all;
                               // CaptureStart: seconds; CaptureGet, CaptureDelete: its id, 0 = all
  uint8_t         sig[64] = {};  // OtaBegin: ECDSA P-256 r||s
};

// Parses one line, without its newline. Case-sensitive, single spaces or more between words.
Command parse(const char* line);

}  // namespace aqualink::console

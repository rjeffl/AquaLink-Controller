// SPDX-License-Identifier: MIT
//
// The five tasks of PRD §7.2 and the queues between them. Task FW-06.
//
//   io     25 Hz  core 1  prio 5  DI read and debounce, relay writes, button poll. The
//                                 internal I2C bus's only user. Never waits on anything
//                                 but its own period.
//   logic   2 Hz  core 1  prio 4  Controller: interlock, alerts, lamp, pressure. Reads the latest
//                                 inputs, writes the outputs. Never touches the network.
//   ui     10 Hz  core 0  prio 3  Screens, buzzer and the confirm guard (FR-UI1 to FR-UI4).
//   comms  20 Hz  core 1  prio 2  The log queue to USB serial, and the serial console.
//                                 FW-07 adds MQTT.
//   store  10 Hz  core 0  prio 1  The event and log rings in flash (FW-11), and throttled
//                                 config commits once a second.
//
// Data moves only through queues, so no task reads another's state:
//   io    -> logic  DiFrame       mailbox (length 1, overwritten)
//   logic -> io     Outputs       mailbox
//   io    -> logic  analog::Frame  queue, every good Waveshare read (FW-12). A full one drops
//                                 the oldest, so what's left is current, and counts.
//   io    -> logic  power::Board  mailbox, the LM75 and INA226 every 10 s while `mains` measures
//   logic -> ui, comms  Snapshot and alert list  mailboxes
//   io    -> ui     button bits   queue
//   comms -> ui     ui::NetView   mailbox, for the device page
//   ui    -> logic  panel action  queue. Only the ui task writes it: the only path to
//                                 panelClear() (FR-UI3).
//   logic -> ui     why a panel action was refused  mailbox
//   ui    -> io     status light  mailbox
//   comms -> logic  command       queues. No command kind clears a latch.
//   any   -> store  Event, log line  queues. A full one drops and counts.
//   comms -> store  StoreRequest; back come the outage summary and dump lines  queues
//   logic -> io     unix seconds  mailbox, NTP's time for the RTC
//   comms -> io     sim knob      queue, stamplc_sim build only
// The controller and config are touched only under one mutex, held by logic for its tick
// and by store for its commit. NVS access happens only under it.
//
// Simulation mode (FR-DX1) is the `stamplc_sim` build (AQUALINK_SIM=1): io takes its raw
// inputs from sim::Plant, and both relays are held off whatever logic asks for, so a sim
// build that reaches the live panel can't move water.

#pragma once

#include "clock/clock.h"
#include "logic/controller.h"
#include "logic/warm_reset.h"

namespace aqualink::app {

// Logs go through a queue to the comms task from here on (PRD §7.2: no caller blocks on
// the serial port). Call once, before start().
void begin_log_queue();

// Boot: NVS, config, wall time from `rtc_unix` (0 if the RTC had nothing), the controller.
// Then the tasks. setup() calls it last, holding the I2C bus until io claims it. `fw` is
// the version and commit for Discovery and state/health ("0.1.0+g1a2b3c4"); only main.cpp
// sees the commit define. `boot` is what setup() did with the relays (FR-A8).
void start(controller::BootReason reason, int64_t rtc_unix, const char* fw,
           const warm::Boot& boot);

}  // namespace aqualink::app

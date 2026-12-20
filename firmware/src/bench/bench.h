// SPDX-License-Identifier: MIT
//
// BENCH ONLY (task BN-08): forced resets.
//
// Built by env:stamplc_bench alone. env:stamplc leaves this directory out and never sees a
// call to it. Every input is real: since FW-26, K4 stands in for the Viqua's ready contact on
// DI 2, or a person at the switch. Never run it with a valve or a Viqua connected. It adds no way to clear a latch, and no way to open the valve past the interlock
// logic.

#pragma once

namespace aqualink::bench {

// `bench panic|iwdt|twdt|corrupt|rollback confirm`. False if the line isn't a bench command.
// All but a bad one reset the controller and don't return. Comms task.
bool handle(const char* line, void (*reply)(const char*));

}  // namespace aqualink::bench

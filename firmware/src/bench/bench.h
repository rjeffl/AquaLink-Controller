// SPDX-License-Identifier: MIT
//
// BENCH ONLY (task BN-08): forced resets, and a stand-in for the Viqua's ready contact.
//
// Built by env:stamplc_bench alone. env:stamplc leaves this directory out and never sees a
// call to it. This build's DI 2 is made up, so it must never run with a valve or a Viqua
// connected. It adds no way to clear a latch, and no way to open the valve past the interlock
// logic.

#pragma once

#include <cstdint>

namespace aqualink::bench {

// `bench panic|iwdt|twdt|corrupt|rollback confirm`. False if the line isn't a bench command.
// All but a bad one reset the controller and don't return. Comms task.
bool handle(const char* line, void (*reply)(const char*));

// DI 2 as a healthy Viqua would drive it: not ready with UV off, ready kWarmupMs after UV
// power-on, and ready at once if UV was already on at the first call (held through a reset).
// The other inputs stay real. `io` task, each pass.
uint8_t viqua_contact(uint8_t raw, bool uv_power, uint32_t now_ms);

}  // namespace aqualink::bench

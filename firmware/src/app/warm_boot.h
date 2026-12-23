// SPDX-License-Identifier: MIT
//
// The device half of relay state through a warm reset (FR-A7, FR-A8). Task FW-23.
// SAFETY-CRITICAL. logic/warm_reset.* decides; this holds its record in RTC memory, applies the
// decision through the board layer, and runs the backstop timer.

#pragma once

#include <esp_system.h>

#include "board/board_stamplc.h"
#include "logic/warm_reset.h"

namespace aqualink::warm_boot {

// The first thing setup() does (FR-A7): every relay off, except one that FR-A8 says to hold.
// With one held, K2-K4 included (FR-A9), it also arms the backstop: a boot that hasn't validated 12 s later, hung in
// setup() say, restarts with every relay off. A simulation build never holds.
const warm::Boot& relays_first(esp_reset_reason_t reason);

// board_begin(), then board_ac_begin(), and a check that each held relay is still on. If one
// isn't, every relay goes off.
void board_start();

// The logic task, once a tick from when the boot has validated, or a command has changed a mode.
void save(const warm::Record& r);
void stop_backstop();

// The io task, on every pass (FR-UV9): `alone` while the relays are written with Relay 1 on and UV
// off, which only an interlock test does. Past kTestBackstopMs of it the unit restarts, and a
// restart in a test turns every safety relay off. It acts only if the io task hangs or its writes
// to the relay fail: logic and HoldGuard come first otherwise.
inline constexpr uint32_t kTestBackstopMs = 9750;  // and up to 240 ms to the early write (BN-02)
void test_backstop(bool alone);

#ifdef AQUALINK_BENCH
// BN-08: spoils both copies of the saved record and stops saving, so the next boot finds none.
void bench_corrupt_record();
#endif

}  // namespace aqualink::warm_boot

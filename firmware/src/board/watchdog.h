// SPDX-License-Identifier: MIT
//
// Hardware watchdog (FR-A4). Task FW-05.
//
// The ESP-IDF task watchdog on the S3's timer group, with panic on: a subscribed task that
// stops feeding for kWatchdogTimeoutS reboots the unit. The reboot then runs FR-A7's
// relays-off write first, and the interlock boots closed with its persisted latches
// (FR-A4: valve closed, latches preserved). The idle task on CPU 0 stays watched too,
// as the core configures it.
//
// FW-06 subscribes each of the five tasks (§7.2) from inside the task. Until then setup()
// subscribes the Arduino loop task.

#pragma once

#include <cstdint>

namespace aqualink {

inline constexpr uint32_t kWatchdogTimeoutS = 5;

// Sets the timeout with panic on. Safe to call when the core already started the
// watchdog: IDF 4.4 then updates the timeout and panic setting. False on an IDF error.
bool watchdog_begin(uint32_t timeout_s = kWatchdogTimeoutS);

// Subscribes the calling task. It must then feed at least every timeout.
bool watchdog_subscribe();

// Feeds for the calling task.
void watchdog_feed();

}  // namespace aqualink

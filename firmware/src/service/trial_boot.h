// SPDX-License-Identifier: MIT
//
// Trial boot after an OTA (FR-C5, D11). Task FW-19.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// A new image boots on trial: the bootloader marks it pending, and a reset before it's
// marked good boots the last good image. This image marks itself good once its tasks run
// and it has reached the broker. If that hasn't happened within kTrialTimeoutMs it rolls
// back on purpose, so an image that can't reach the broker doesn't stay. The broker being
// down for the whole window rolls back too; the old image is the one known to work.
//
// The logic task asks once per tick, so a wedged comms task can't hold off the rollback.

#pragma once

#include <cstdint>

namespace aqualink::trial {

inline constexpr uint32_t kTrialTimeoutMs = 10 * 60 * 1000;

enum class Verdict : uint8_t { None, Wait, MarkGood, RollBack };

// `pending`: this image is on trial. `broker_seen`: comms has connected to the broker
// at least once since boot. Called from a running task, so the tasks have started.
Verdict decide(bool pending, bool broker_seen, uint32_t uptime_ms);

const char* wire(Verdict v);

}  // namespace aqualink::trial

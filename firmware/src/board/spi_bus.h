// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Robert J. Lee
//
// The one SPI lock. Copied from GateLink (THIRD-PARTY.md); task FW-01.
//
// The LCD (CS G12) and the microSD (CS G10) share G7/G8/G9. Each driver locks only its own
// transactions, and an SD sector with its CS spans more than one. Every access to either
// holds this lock for the whole operation.
//
// The `io` task never takes it: it waits on nothing but its period (PRD §7.2).

#pragma once

namespace aqualink {

// Creates the mutex. setup() calls it before any task starts.
void spi_bus_init();

// Holds the lock for its scope. Waits as long as it takes: an SD write holds the bus for
// up to 59 ms, and a caller that gave up would drop a frame or a log line instead.
class SpiLock {
 public:
  SpiLock();
  ~SpiLock();
  SpiLock(const SpiLock&)            = delete;
  SpiLock& operator=(const SpiLock&) = delete;
};

}  // namespace aqualink

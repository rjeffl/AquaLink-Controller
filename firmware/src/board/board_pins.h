// SPDX-License-Identifier: MIT
//
// StamPLC pins the board layer sets itself, as data. Task FW-01. GateLink kept these in
// its carrier profile beside its radio; AquaLink has no carrier.

#pragma once

#include <cstdint>

namespace aqualink {

// The LCD and microSD bus (spi_bus.h). M5StamPLC's pin_config.h names the same pins.
inline constexpr int8_t kSpiSck  = 7;
inline constexpr int8_t kSpiMiso = 9;
inline constexpr int8_t kSpiMosi = 8;
inline constexpr int8_t kSdCs    = 10;

// PWR-485 (PRD §6.3). The transceiver's direction pin is driven as UART1's RTS in RS485
// half-duplex mode, so the UART switches it around each frame. Same as pin_config.h.
inline constexpr int8_t kRs485Tx  = 0;
inline constexpr int8_t kRs485Rx  = 39;
inline constexpr int8_t kRs485Dir = 46;

}  // namespace aqualink

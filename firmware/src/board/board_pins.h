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

}  // namespace aqualink

// SPDX-License-Identifier: MIT
//
// modbus::Port on the StamPLC's PWR-485: UART1, 8N1, direction pin as RTS in hardware
// RS485 half-duplex mode. Task FW-10. Every call returns at once (PRD §7.2: io never waits).

#pragma once

#include "comms/modbus.h"

namespace aqualink {

class EspRs485Port : public modbus::Port {
 public:
  void   setBaud(uint32_t baud) override;
  void   discardInput() override;
  bool   write(const uint8_t* p, size_t n) override;
  size_t read(uint8_t* p, size_t cap) override;

 private:
  bool started_ = false;
};

}  // namespace aqualink

// SPDX-License-Identifier: MIT
//
// PWR-485 on UART1. Task FW-10. The header has the contract.

#include "board/rs485_esp.h"

#include <Arduino.h>
#include <HardwareSerial.h>

#include "board/board_pins.h"
#include "log/log.h"

namespace aqualink {

void EspRs485Port::setBaud(uint32_t baud) {
  if (started_) {
    Serial1.updateBaudRate(baud);
    return;
  }
  Serial1.begin(baud, SERIAL_8N1, kRs485Rx, kRs485Tx);
  const bool pins = Serial1.setPins(kRs485Rx, kRs485Tx, -1, kRs485Dir);
  const bool mode = Serial1.setMode(UART_MODE_RS485_HALF_DUPLEX);
  if (!pins || !mode) LOG_E("modbus", "uart1 setup failed pins=%d mode=%d", pins, mode);
  started_ = true;
}

void EspRs485Port::discardInput() {
  while (Serial1.available() > 0) Serial1.read();
}

// 8 bytes go straight into the 128-byte hardware FIFO.
bool EspRs485Port::write(const uint8_t* p, size_t n) { return Serial1.write(p, n) == n; }

size_t EspRs485Port::read(uint8_t* p, size_t cap) {
  size_t n = 0;
  while (n < cap && Serial1.available() > 0) {
    const int b = Serial1.read();
    if (b < 0) break;
    p[n++] = static_cast<uint8_t>(b);
  }
  return n;
}

}  // namespace aqualink

// SPDX-License-Identifier: MIT
//
// Modbus RTU frames: the three function codes AquaLink uses (FC03, FC04, FC06), the CRC,
// and response decoding. Task FW-10. No library: PRD §16.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::rtu {

inline constexpr uint8_t kReadHolding = 0x03;
inline constexpr uint8_t kReadInput   = 0x04;
inline constexpr uint8_t kWriteSingle = 0x06;

inline constexpr size_t   kRequestLen = 8;    // every request AquaLink sends
inline constexpr uint16_t kMaxRegs    = 16;   // the most any read asks for
inline constexpr size_t   kMaxFrame   = 5 + 2 * kMaxRegs;

// One request. `count` is the register count for FC03/FC04, the value for FC06.
struct Request {
  uint8_t  addr  = 1;
  uint8_t  fc    = kReadInput;
  uint16_t reg   = 0;
  uint16_t count = 1;
};

enum class Result : uint8_t {
  Incomplete,  // not enough bytes yet
  Ok,
  Exception,   // the slave answered with an exception code
  BadCrc,
  BadFrame,    // wrong address, function, byte count or echo of a write
};

const char* wire(Result r);

// CRC-16/MODBUS (poly 0xA001 reflected, init 0xFFFF). Sent low byte first.
uint16_t crc16(const uint8_t* p, size_t n);

// Writes the 8-byte request frame. Returns kRequestLen, or 0 for a request that can't be
// encoded (unknown function, a read of 0 or more than kMaxRegs registers).
size_t encode(const Request& rq, uint8_t* out, size_t cap);

// The length of a full normal response to `rq`. An exception response is 5 bytes.
size_t response_len(const Request& rq);

// Decodes the response to `rq` from the bytes received so far. On Ok, a read fills
// `regs` (rq.count values) and a write needs no output. On Exception, `*exc` is the code.
Result decode(const Request& rq, const uint8_t* buf, size_t len, uint16_t* regs, uint8_t* exc);

// Time on the wire for `bytes` at `baud`, 8N1 (10 bits a byte), rounded up to whole ms.
uint32_t wire_ms(uint32_t baud, size_t bytes);

}  // namespace aqualink::rtu

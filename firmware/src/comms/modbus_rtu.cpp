// SPDX-License-Identifier: MIT
//
// Modbus RTU frames. Task FW-10. The header has the contract.

#include "comms/modbus_rtu.h"

namespace aqualink::rtu {

namespace {

bool is_read(uint8_t fc) { return fc == kReadHolding || fc == kReadInput; }

bool crc_ok(const uint8_t* p, size_t n) {
  if (n < 3) return false;
  const uint16_t c = crc16(p, n - 2);
  return p[n - 2] == (c & 0xFF) && p[n - 1] == (c >> 8);
}

}  // namespace

const char* wire(Result r) {
  switch (r) {
    case Result::Incomplete: return "incomplete";
    case Result::Ok:         return "ok";
    case Result::Exception:  return "exception";
    case Result::BadCrc:     return "bad_crc";
    case Result::BadFrame:   return "bad_frame";
  }
  return "?";
}

uint16_t crc16(const uint8_t* p, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; ++i) {
    crc ^= p[i];
    for (int b = 0; b < 8; ++b) crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0xA001)
                                                : static_cast<uint16_t>(crc >> 1);
  }
  return crc;
}

size_t encode(const Request& rq, uint8_t* out, size_t cap) {
  if (cap < kRequestLen) return 0;
  if (is_read(rq.fc)) {
    if (rq.count == 0 || rq.count > kMaxRegs) return 0;
  } else if (rq.fc != kWriteSingle) {
    return 0;
  }
  out[0] = rq.addr;
  out[1] = rq.fc;
  out[2] = static_cast<uint8_t>(rq.reg >> 8);
  out[3] = static_cast<uint8_t>(rq.reg & 0xFF);
  out[4] = static_cast<uint8_t>(rq.count >> 8);
  out[5] = static_cast<uint8_t>(rq.count & 0xFF);
  const uint16_t c = crc16(out, 6);
  out[6] = static_cast<uint8_t>(c & 0xFF);
  out[7] = static_cast<uint8_t>(c >> 8);
  return kRequestLen;
}

size_t response_len(const Request& rq) {
  return is_read(rq.fc) ? 5 + 2 * static_cast<size_t>(rq.count) : kRequestLen;
}

Result decode(const Request& rq, const uint8_t* buf, size_t len, uint16_t* regs, uint8_t* exc) {
  if (len < 2) return Result::Incomplete;
  if (buf[0] != rq.addr) return Result::BadFrame;
  if (buf[1] == (rq.fc | 0x80)) {
    if (len < 5) return Result::Incomplete;
    if (!crc_ok(buf, 5)) return Result::BadCrc;
    if (exc != nullptr) *exc = buf[2];
    return Result::Exception;
  }
  if (buf[1] != rq.fc) return Result::BadFrame;

  const size_t want = response_len(rq);
  if (is_read(rq.fc)) {
    if (len < 3) return Result::Incomplete;
    if (buf[2] != 2 * rq.count) return Result::BadFrame;
  }
  if (len < want) return Result::Incomplete;
  if (!crc_ok(buf, want)) return Result::BadCrc;

  if (is_read(rq.fc)) {
    for (uint16_t i = 0; i < rq.count; ++i) {
      regs[i] = static_cast<uint16_t>((buf[3 + 2 * i] << 8) | buf[4 + 2 * i]);
    }
    return Result::Ok;
  }
  // FC06 echoes the register and value it wrote.
  const uint16_t reg = static_cast<uint16_t>((buf[2] << 8) | buf[3]);
  const uint16_t val = static_cast<uint16_t>((buf[4] << 8) | buf[5]);
  return reg == rq.reg && val == rq.count ? Result::Ok : Result::BadFrame;
}

uint32_t wire_ms(uint32_t baud, size_t bytes) {
  if (baud == 0) return 0;
  const uint64_t bits = static_cast<uint64_t>(bytes) * 10 * 1000;
  return static_cast<uint32_t>((bits + baud - 1) / baud);
}

}  // namespace aqualink::rtu

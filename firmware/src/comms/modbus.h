// SPDX-License-Identifier: MIT
//
// RS485 master, Waveshare driver, polling scheduler and staleness (FR-P1). Task FW-10.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The UART sits behind `Port`;
// board/rs485_esp.cpp is the StamPLC's.
//
// The io task calls Master::tick() once a pass (25 Hz, PRD §7.2) and never waits on the
// bus. A pass collects the reply to the request the previous pass sent, then sends the
// next one, so one FC04 read of all eight channels goes out every pass: FR-P1's 25 Hz. A
// reply still incomplete when its timeout has passed counts as a timeout.
//
// Freshness (FR-P1, RISK-1): a channel's sample is new only when its value changed, and it
// is timestamped on the pass that received it. A module that repeats a stale sample shows
// as ages that grow while reads succeed.
//
// Commissioning (PRD §6.2) runs on request in place of the poll, one request a pass, at
// the module's current baud: read the firmware version, set AI1–AI4 to 0–10 V and read
// them back, then set 115200 baud, no parity, and confirm at 115200. The address stays 1.

#pragma once

#include <cstddef>
#include <cstdint>

#include "comms/modbus_rtu.h"

namespace aqualink::modbus {

// The Waveshare Modbus RTU Analog Input 8CH (B) register map (PRD §6.2).
namespace ws {
inline constexpr uint8_t  kChannels   = 8;
inline constexpr uint16_t kRegData    = 0x0000;  // FC04, mV in the voltage ranges
inline constexpr uint16_t kRegRange   = 0x1000;  // FC03/FC06, one per channel
inline constexpr uint16_t kRegUart    = 0x2000;  // high byte parity, low byte baud code
inline constexpr uint16_t kRegAddr    = 0x4000;
inline constexpr uint16_t kRegVersion = 0x8000;  // FC03, value / 100 = version
inline constexpr uint16_t kRange0To10V    = 0;   // (B) variant; the standard one is 0–5 V
inline constexpr uint8_t  kRangedChannels = 4;   // AI1–AI4 (PRD §6.2 channel table)
inline constexpr uint8_t  kParityNone     = 0;   // the wiki's two tables disagree on 1 and 2

// The baud code for 4x2000's low byte, or -1 for a rate the module doesn't offer.
int baud_code(uint32_t baud);
}  // namespace ws

inline constexpr uint8_t  kAddr          = 1;
inline constexpr uint32_t kBaud          = 115200;  // PRD §6.3
inline constexpr uint32_t kTurnaroundMs  = 30;      // allowance for the slave's reply
inline constexpr uint32_t kCommFailMs    = 1000;    // FR-P4: reads failing this long

// The UART. Every call returns at once.
class Port {
 public:
  virtual ~Port() = default;
  virtual void   setBaud(uint32_t baud) = 0;
  virtual void   discardInput() = 0;
  virtual bool   write(const uint8_t* p, size_t n) = 0;
  virtual size_t read(uint8_t* p, size_t cap) = 0;  // what has arrived so far
};

enum class Commission : uint8_t { Idle, Running, Done, Failed };
const char* wire(Commission c);

// What the io task hands on, by mailbox. Times are the io pass's millis().
struct View {
  uint32_t now_ms = 0;
  uint16_t regs[ws::kChannels] = {};
  bool     have = false;                     // at least one good read since boot
  uint8_t  fresh = 0;                        // channels whose value changed on the last read
  uint32_t new_ms[ws::kChannels] = {};       // when each channel last changed
  uint32_t changes[ws::kChannels] = {};      // value changes since boot (RISK-1)
  uint32_t read_ok_ms = 0;                   // the last good poll
  uint32_t polls = 0, ok = 0;
  uint32_t timeouts = 0, crc = 0, exceptions = 0, frames = 0;
  uint32_t baud = kBaud;
  uint16_t version = 0;                      // 4x8000, 0 until read
  Commission commission = Commission::Idle;
  char       commission_note[48] = {};

  uint32_t errors() const { return timeouts + crc + exceptions + frames; }
  // FR-P4's Modbus condition: no good read for kCommFailMs (or none yet).
  bool comm_ok() const { return have && now_ms - read_ok_ms < kCommFailMs; }
  uint32_t age_ms(uint8_t ch) const { return now_ms - new_ms[ch]; }
};

class Master {
 public:
  explicit Master(Port& port) : port_(port) {}

  void begin(uint32_t now_ms);
  void tick(uint32_t now_ms);

  // Starts commissioning at `from_baud`. False if it's already running or the rate isn't
  // one the module offers.
  bool startCommission(uint32_t from_baud);

  const View& view() const { return v_; }

 private:
  enum class Step : uint8_t {
    Poll, Version, Range, RangeCheck, Uart, Confirm,
  };

  rtu::Request next_request() const;
  void send(const rtu::Request& rq, uint32_t now_ms);
  void complete(rtu::Result r, uint32_t now_ms);
  void on_poll(rtu::Result r, uint32_t now_ms);
  void on_commission(rtu::Result r);
  void finish(Commission c, const char* note);

  Port&        port_;
  View         v_;
  Step         step_ = Step::Poll;
  uint8_t      range_ch_ = 0;
  bool         in_flight_ = false;
  rtu::Request rq_;
  uint8_t      tx_[rtu::kRequestLen] = {};
  uint32_t     sent_ms_ = 0;
  uint32_t     timeout_ms_ = 0;
  uint8_t      rx_[rtu::kMaxFrame + rtu::kRequestLen] = {};
  size_t       rx_len_ = 0;
  uint16_t     regs_[rtu::kMaxRegs] = {};
  uint8_t      exc_ = 0;
  uint32_t     pending_from_ = 0;    // commissioning asked for, at this baud
  bool         echo_ = false;        // the transceiver hears its own requests
  bool         comm_was_ok_ = false;
};

}  // namespace aqualink::modbus

// SPDX-License-Identifier: MIT
//
// RS485 master and Waveshare driver. Task FW-10. The header has the design.

#include "comms/modbus.h"

#include <cstdio>
#include <cstring>

#include "log/log.h"

namespace aqualink::modbus {

namespace {
constexpr const char* kTag = "modbus";
}

int ws::baud_code(uint32_t baud) {
  static constexpr uint32_t kRates[] = {4800, 9600, 19200, 38400, 57600, 115200, 128000, 256000};
  for (int i = 0; i < 8; ++i) {
    if (kRates[i] == baud) return i;
  }
  return -1;
}

const char* wire(Commission c) {
  switch (c) {
    case Commission::Idle:    return "idle";
    case Commission::Running: return "running";
    case Commission::Done:    return "done";
    case Commission::Failed:  return "failed";
  }
  return "?";
}

void Master::begin(uint32_t now_ms) {
  port_.setBaud(kBaud);
  v_      = View{};
  v_.baud = kBaud;
  v_.now_ms = now_ms;
  LOG_I(kTag, "rs485 addr=%u baud=%u", static_cast<unsigned>(kAddr),
        static_cast<unsigned>(kBaud));
}

bool Master::startCommission(uint32_t from_baud) {
  if (v_.commission == Commission::Running || pending_from_ != 0) return false;
  if (ws::baud_code(from_baud) < 0) return false;
  pending_from_ = from_baud;
  return true;
}

void Master::tick(uint32_t now_ms) {
  v_.now_ms = now_ms;

  if (in_flight_) {
    rx_len_ += port_.read(rx_ + rx_len_, sizeof rx_ - rx_len_);
    // A transceiver that hears its own request puts it ahead of the reply. A read's reply
    // can't start with the request's bytes (byte 2 is a count, not a register), so a read
    // shows whether there is an echo; a write's reply is identical to its request, so it
    // takes that answer on trust.
    const bool starts_with_tx = rx_len_ >= rtu::kRequestLen &&
                                std::memcmp(rx_, tx_, rtu::kRequestLen) == 0;
    if (starts_with_tx && rq_.fc != rtu::kWriteSingle) echo_ = true;
    size_t skip = 0;
    if (echo_ && starts_with_tx) skip = rtu::kRequestLen;
    const rtu::Result r = rtu::decode(rq_, rx_ + skip, rx_len_ - skip, regs_, &exc_);
    if (r == rtu::Result::Incomplete && now_ms - sent_ms_ < timeout_ms_) return;
    in_flight_ = false;
    if (step_ == Step::Poll) {
      on_poll(r, now_ms);
    } else {
      on_commission(r);
    }
  }

  const bool ok = v_.comm_ok();
  if (ok != comm_was_ok_) {
    if (ok) {
      LOG_I(kTag, "reads ok baud=%u", static_cast<unsigned>(v_.baud));
    } else {
      LOG_W(kTag, "reads failing timeouts=%u crc=%u exc=%u frame=%u",
            static_cast<unsigned>(v_.timeouts), static_cast<unsigned>(v_.crc),
            static_cast<unsigned>(v_.exceptions), static_cast<unsigned>(v_.frames));
    }
    comm_was_ok_ = ok;
  }

  if (pending_from_ != 0 && step_ == Step::Poll) {
    port_.setBaud(pending_from_);
    v_.baud       = pending_from_;
    pending_from_ = 0;
    range_ch_     = 0;
    step_         = Step::Version;
    v_.commission = Commission::Running;
    snprintf(v_.commission_note, sizeof v_.commission_note, "reading version");
    LOG_I(kTag, "commission start baud=%u", static_cast<unsigned>(v_.baud));
  }
  send(next_request(), now_ms);
}

rtu::Request Master::next_request() const {
  rtu::Request rq;
  rq.addr = kAddr;
  switch (step_) {
    case Step::Poll:
      rq.fc = rtu::kReadInput, rq.reg = ws::kRegData, rq.count = ws::kChannels;
      break;
    case Step::Version:
    case Step::Confirm:
      rq.fc = rtu::kReadHolding, rq.reg = ws::kRegVersion, rq.count = 1;
      break;
    case Step::Range:
      rq.fc = rtu::kWriteSingle, rq.reg = static_cast<uint16_t>(ws::kRegRange + range_ch_);
      rq.count = ws::kRange0To10V;
      break;
    case Step::RangeCheck:
      rq.fc = rtu::kReadHolding, rq.reg = ws::kRegRange, rq.count = ws::kRangedChannels;
      break;
    case Step::Uart:
      rq.fc    = rtu::kWriteSingle, rq.reg = ws::kRegUart;
      rq.count = static_cast<uint16_t>((ws::kParityNone << 8) | ws::baud_code(kBaud));
      break;
  }
  return rq;
}

void Master::send(const rtu::Request& rq, uint32_t now_ms) {
  if (rtu::encode(rq, tx_, sizeof tx_) == 0) return;
  rq_ = rq;
  port_.discardInput();
  port_.write(tx_, rtu::kRequestLen);
  in_flight_  = true;
  rx_len_     = 0;
  sent_ms_    = now_ms;
  timeout_ms_ = rtu::wire_ms(v_.baud, rtu::kRequestLen + rtu::response_len(rq)) + kTurnaroundMs;
  if (step_ == Step::Poll) ++v_.polls;
}

void Master::on_poll(rtu::Result r, uint32_t now_ms) {
  switch (r) {
    case rtu::Result::Ok: break;
    case rtu::Result::Incomplete: ++v_.timeouts;   return;
    case rtu::Result::Exception:  ++v_.exceptions; return;
    case rtu::Result::BadCrc:     ++v_.crc;        return;
    case rtu::Result::BadFrame:   ++v_.frames;     return;
  }
  uint8_t fresh = 0;
  for (uint8_t ch = 0; ch < ws::kChannels; ++ch) {
    if (!v_.have || regs_[ch] != v_.regs[ch]) {
      fresh |= static_cast<uint8_t>(1u << ch);
      v_.regs[ch]   = regs_[ch];
      v_.new_ms[ch] = now_ms;
      ++v_.changes[ch];
    }
  }
  v_.fresh      = fresh;
  v_.have       = true;
  v_.read_ok_ms = now_ms;
  ++v_.ok;
}

void Master::on_commission(rtu::Result r) {
  const bool ok = r == rtu::Result::Ok;
  char       why[48];
  switch (step_) {
    case Step::Poll:
      return;
    case Step::Version:
      if (!ok) {
        snprintf(why, sizeof why, "no answer at %u (%s)", static_cast<unsigned>(v_.baud),
                 rtu::wire(r));
        finish(Commission::Failed, why);
        return;
      }
      v_.version = regs_[0];
      LOG_I(kTag, "commission version=%u.%02u", static_cast<unsigned>(v_.version / 100),
            static_cast<unsigned>(v_.version % 100));
      snprintf(v_.commission_note, sizeof v_.commission_note, "setting ranges");
      step_ = Step::Range;
      return;
    case Step::Range:
      if (!ok) {
        snprintf(why, sizeof why, "range write AI%u (%s)", static_cast<unsigned>(range_ch_ + 1),
                 rtu::wire(r));
        finish(Commission::Failed, why);
        return;
      }
      if (++range_ch_ == ws::kRangedChannels) step_ = Step::RangeCheck;
      return;
    case Step::RangeCheck:
      for (uint8_t ch = 0; ok && ch < ws::kRangedChannels; ++ch) {
        if (regs_[ch] != ws::kRange0To10V) {
          snprintf(why, sizeof why, "range readback AI%u=%u", static_cast<unsigned>(ch + 1),
                   static_cast<unsigned>(regs_[ch]));
          finish(Commission::Failed, why);
          return;
        }
      }
      if (!ok) {
        snprintf(why, sizeof why, "range readback (%s)", rtu::wire(r));
        finish(Commission::Failed, why);
        return;
      }
      LOG_I(kTag, "commission ranges AI1-AI%u=0-10V", static_cast<unsigned>(ws::kRangedChannels));
      snprintf(v_.commission_note, sizeof v_.commission_note, "setting %u baud",
               static_cast<unsigned>(kBaud));
      step_ = Step::Uart;
      return;
    case Step::Uart:
      // The module may switch rate before it replies, so a timeout here isn't a failure:
      // the confirm read at the new rate decides.
      if (!ok && r != rtu::Result::Incomplete) {
        snprintf(why, sizeof why, "baud write (%s)", rtu::wire(r));
        finish(Commission::Failed, why);
        return;
      }
      LOG_I(kTag, "commission baud write %s", ok ? "acknowledged" : "unanswered");
      port_.setBaud(kBaud);
      v_.baud = kBaud;
      step_   = Step::Confirm;
      return;
    case Step::Confirm:
      if (!ok) {
        finish(Commission::Failed, "no answer at 115200: power-cycle the module");
        return;
      }
      v_.version = regs_[0];
      finish(Commission::Done, "115200 confirmed");
      return;
  }
}

void Master::finish(Commission c, const char* note) {
  snprintf(v_.commission_note, sizeof v_.commission_note, "%s", note);
  v_.commission = c;
  if (v_.baud != kBaud) {
    port_.setBaud(kBaud);
    v_.baud = kBaud;
  }
  step_ = Step::Poll;
  if (c == Commission::Done) {
    LOG_I(kTag, "commission done: %s", note);
  } else {
    LOG_E(kTag, "commission failed: %s", note);
  }
}

}  // namespace aqualink::modbus

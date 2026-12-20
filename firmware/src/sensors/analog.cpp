// SPDX-License-Identifier: MIT
//
// The Waveshare's shared health (FR-P1, FR-P4). Task FW-09. Arduino-free.

#include "sensors/analog.h"

#include <cstdio>
#include <cstring>

namespace aqualink::analog {

using alerts::AlertId;
using alerts::Severity;

bool next_frame(const modbus::View& v, uint32_t* seen_ok, Frame* out) {
  if (!v.have || v.ok == *seen_ok) return false;
  *seen_ok  = v.ok;
  out->t_ms = v.read_ok_ms;
  std::memcpy(out->mv, v.regs, sizeof out->mv);
  out->fresh = v.fresh;
  return true;
}

uint64_t Ticks::to(uint32_t t_ms) {
  if (!started_) {
    started_ = true;
    now_     = t_ms;
    return now_;
  }
  const int32_t d = static_cast<int32_t>(t_ms - static_cast<uint32_t>(now_));
  if (d > 0) now_ += static_cast<uint32_t>(d);
  return now_;
}

bool FrontEnd::stale(uint64_t t) {
  const uint64_t limit = 1000ull * cfg_.u32(config::Key::AiFrozenS);
  frozen_ = have_ && !rail_out_ && t - last_change_ > limit;
  return t - (have_ ? last_ok_ : start_) > modbus::kCommFailMs || frozen_;
}

void FrontEnd::sample(const Frame& f) {
  const uint64_t t = ticks_.to(f.t_ms);
  if (!started_) {
    started_ = true;
    start_   = t;
  }
  if (stale(t)) comm_lost_ = true, comm_recovering_ = false;  // a gap no tick saw

  if (!have_ || f.fresh != 0) last_change_ = t;
  have_    = true;
  last_ok_ = t;
  rail_mv_ = f.mv[kAiRail];

  if (rail_mv_ < kRailMinMv || rail_mv_ > kRailMaxMv) {
    if (!rail_out_) rail_bad_since_ = t;
    rail_out_        = true;
    rail_recovering_ = false;
  } else if (rail_out_) {
    if (!rail_recovering_) rail_good_since_ = t;
    rail_recovering_ = true;
    if (t - rail_good_since_ >= kRecoverMs) rail_out_ = false;
  }

  if (comm_lost_ && !stale(t)) {
    if (!comm_recovering_) comm_good_since_ = t;
    comm_recovering_ = true;
    if (t - comm_good_since_ >= kRecoverMs) comm_lost_ = false;
  }
}

void FrontEnd::tick(uint32_t t_ms, clock::Now now) {
  const uint64_t t = ticks_.to(t_ms);
  if (!started_) {
    started_ = true;
    start_   = t;
  }
  if (stale(t)) comm_lost_ = true, comm_recovering_ = false;

  if (comm_lost_ != comm_alert_) {
    comm_alert_ = comm_lost_;
    if (comm_lost_) {
      alerts_.raise(AlertId::ModbusComm, Severity::Alarm,
                    frozen_ ? "Waveshare readings frozen" : "No Waveshare reading for over 1 s",
                    now);
    } else {
      alerts_.resolve(AlertId::ModbusComm, now);
    }
  }
  if (comm_lost_ || !have_) return;  // the rail is unknown: its alert stays as it is

  if (!rail_alert_ && rail_out_ && last_ok_ - rail_bad_since_ > kFaultMs) {
    char why[alerts::kReasonCap];
    std::snprintf(why, sizeof why, "Rail %.2f V, outside 4.5 to 5.5 V", rail_mv_ / 1000.0);
    alerts_.raise(AlertId::TransducerRail, Severity::Alarm, why, now);
    rail_alert_ = true;
  } else if (rail_alert_ && !rail_out_) {
    alerts_.resolve(AlertId::TransducerRail, now);
    rail_alert_ = false;
  }
}

void FrontEnd::stop(clock::Now now) {
  if (comm_alert_) alerts_.resolve(AlertId::ModbusComm, now);
  if (rail_alert_) alerts_.resolve(AlertId::TransducerRail, now);
  started_ = have_ = false;
  comm_lost_ = frozen_ = comm_recovering_ = false;
  rail_out_ = rail_recovering_ = false;
  comm_alert_ = rail_alert_ = false;
}

Status FrontEnd::status() const {
  if (comm_lost_) return Status::CommLost;
  if (!have_) return Status::Waiting;
  return rail_out_ ? Status::RailOut : Status::Ok;
}

}  // namespace aqualink::analog

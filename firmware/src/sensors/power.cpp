// SPDX-License-Identifier: MIT
//
// Mains sense and the mains-loss decision (FR-PW1 to FR-PW7). Task FW-15. Arduino-free.
// SAFETY-CRITICAL: read power.h's rules before changing anything here.

#include "sensors/power.h"

#include <cstdio>
#include <cstring>

#include "log/log.h"

namespace aqualink::power {

namespace {

using alerts::AlertId;
using config::Key;

constexpr const char* kTag = "power";

constexpr uint8_t kMagic[4] = {'A', 'Q', 'P', 'W'};
constexpr uint8_t kVersion  = 1;
// magic 4, version 1, shutdown and RideEnd 1, latest 4, count 4, CRC 4
static_assert(Monitor::kLen == 18, "the layout below");

// The LM75B's range, and what the INA226 can see. The controller doesn't run below about 6 V, but on USB
// power VIN floats near 0, so only a dead 0 is left out.
constexpr float kMinC = -55, kMaxC = 125, kMinV = 0.05f, kMaxV = 36;

void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (8 * i);
  return v;
}

int32_t to_i32(uint64_t v) { return v > INT32_MAX ? INT32_MAX : static_cast<int32_t>(v); }

}  // namespace

const char* wire(RideEnd e) {
  switch (e) {
    case RideEnd::Restored: return "restored";
    case RideEnd::Shutdown: return "shutdown";
    case RideEnd::None:     break;
  }
  return "";
}

void Monitor::begin(clock::Now, bool uv_held) {
  bool stored = false;
  load(&stored);
  if (!stored) return;
  if (acts() && !uv_held) {
    startOutage(false);
    recorded_ = true;  // when it fired
    shutdown_ = true;
    LOG_W(kTag, "mains-loss shutdown still in force after a restart");
  } else {
    dirty_ = true;  // flash missed the end of it
  }
}

void Monitor::board(const Board& b, uint32_t t_ms) {
  board_      = b;
  board_ms_   = t_ms;
  have_board_ = true;
}

void Monitor::startOutage(bool seen) {
  out_        = true;
  clean_      = seen;
  recorded_   = false;
  absent_ms_  = 0;
  present_ms_ = 0;
}

void Monitor::endOutage(clock::Now now) {
  LOG_I(kTag, "mains back after %u s", static_cast<unsigned>(absent_ms_ / 1000));
  record(RideEnd::Restored);
  setShutdown(false);
  tell(Told::Nothing, now);
  if (gen_told_) alerts_.resolve(AlertId::GeneratorFail, now);
  gen_told_   = false;
  out_        = false;
  absent_ms_  = 0;
  present_ms_ = 0;
}

void Monitor::record(RideEnd end) {
  if (!clean_ || recorded_) return;
  recorded_ = true;
  last_s_   = static_cast<uint32_t>(to_i32((absent_ms_ + 500) / 1000));
  last_     = end;
  if (count_ < INT32_MAX) ++count_;
  dirty_ = true;
  LOG_I(kTag, "ride-through %u s, %s", static_cast<unsigned>(last_s_), wire(end));
}

void Monitor::setShutdown(bool on) {
  if (shutdown_ == on) return;
  shutdown_ = on;
  dirty_ = urgent_ = true;
  LOG_W(kTag, "mains-loss shutdown %s", on ? "asked for" : "over");
}

void Monitor::tell(Told what, clock::Now now) {
  if (told_ == what) return;
  // Resolved before a change of meaning too, so that the shutdown itself notifies even if the log-only
  // notice before it was acknowledged.
  if (what != Told::Would) alerts_.resolve(AlertId::MainsLossShutdown, now);
  told_ = what;
  if (what == Told::Nothing) return;
  alerts_.raise(AlertId::MainsLossShutdown, alerts::Severity::Alarm,
                what == Told::Did ? "Mains is out: valve closed, UV off"
                                  : "Mains is out past the delay. Set to observe: nothing closed",
                now);
}

void Monitor::tick(const Inputs& in, clock::Now now) {
  // First, with what the last tick decided: the relays have gone out since (app/tasks.cpp).
  if (in.may_write && (dirty_ || unread_) &&
      (urgent_ || !tried_ || now.mono_s - last_commit_s_ >= wait_s_)) {
    commit(now);
  }

  const uint32_t dt = timing_ ? in.t_ms - last_ms_ : 0;
  // Each span belongs to the reading at its start.
  if (out_ && prev_ == 0) absent_ms_ += dt;
  if (in.di3 < 0) {
    clean_      = false;
    present_ms_ = 0;
  } else {
    if (in.di3 == 0 && !out_) startOutage(prev_ == 1);
    present_ms_ = in.di3 == 1 && prev_ == 1 ? present_ms_ + (dt < kRestoreMs ? dt : kRestoreMs) : 0;
  }

  if (out_ && in.di3 == 0) {
    if (!gen_told_ && absent_ms_ >= cfg_.u32(Key::MainsAlertS) * 1000ull) {
      gen_told_ = true;
      char r[alerts::kReasonCap];
      std::snprintf(r, sizeof r, "Mains out %u s: the generator didn't pick up",
                    static_cast<unsigned>(absent_ms_ / 1000));
      alerts_.raise(AlertId::GeneratorFail, alerts::Severity::Alarm, r, now);
    }
    if (absent_ms_ >= cfg_.u32(Key::MainsLossDelayS) * 1000ull) {
      if (acts() && !shutdown_) {
        record(RideEnd::Shutdown);
        setShutdown(true);
      }
      if (!acts()) tell(Told::Would, now);
    }
  }
  if (!acts()) {
    setShutdown(false);
    if (told_ == Told::Did) tell(Told::Would, now);
  }
  if (shutdown_) {
    tell(Told::Did, now);
  } else if (acts()) {
    tell(Told::Nothing, now);  // "Set to observe" isn't true at `on`
  }
  if (out_ && in.di3 == 1 && present_ms_ >= kRestoreMs) endOutage(now);

  timing_  = true;
  last_ms_ = in.t_ms;
  prev_    = in.di3;
  publish(in.di3, in.t_ms);
}

void Monitor::publish(int8_t di3, uint32_t t_ms) {
  view_.mains               = di3;
  view_.mains_absent_s      = di3 == 0 ? to_i32(absent_ms_ / 1000) : -1;
  view_.mains_loss_shutdown = shutdown_ ? 1 : 0;
  view_.last_ride_through_s = last_ == RideEnd::None ? -1 : to_i32(last_s_);
  view_.last_ride_through_end = last_;
  view_.ride_throughs         = unread_ ? -1 : to_i32(count_);

  if (have_board_ && t_ms - board_ms_ > kBoardStaleMs) have_board_ = false;
  const float c = have_board_ ? board_.enclosure_c : NAN;
  const float v = have_board_ ? board_.vin_v : NAN;
  view_.enclosure_f = c >= kMinC && c <= kMaxC ? c * 1.8f + 32 : NAN;
  view_.vin_v       = v >= kMinV && v <= kMaxV ? v : NAN;
}

void Monitor::stop(clock::Now now, bool may_write) {
  setShutdown(false);
  tell(Told::Nothing, now);
  if (gen_told_) alerts_.resolve(AlertId::GeneratorFail, now);
  gen_told_ = out_ = clean_ = recorded_ = timing_ = have_board_ = false;
  prev_       = -1;
  absent_ms_  = 0;
  present_ms_ = 0;
  view_       = View{};
  if (may_write) flush(now);  // nothing ticks it from here on
}

// Adds the record to what's been counted since boot, which is nothing the first time. `*shutdown`: it
// says one was in force.
bool Monitor::load(bool* shutdown) {
  uint8_t buf[kLen] = {};
  size_t  len       = 0;
  *shutdown         = false;
  unread_           = false;
  if (!be_.read(kKey, buf, sizeof buf, &len)) {
    if (len == 0) return true;
    if (len == storage::Backend::kReadError) {
      LOG_E(kTag, "record unreadable: trying again");
      unread_ = true;
      return false;
    }
  }
  const uint8_t end = buf[5] >> 1;
  if (len != kLen || std::memcmp(buf, kMagic, 4) != 0 || buf[4] != kVersion ||
      end > static_cast<uint8_t>(RideEnd::Shutdown) ||
      get32(buf + kLen - 4) != storage::crc32(buf, kLen - 4)) {
    LOG_E(kTag, "record corrupt len=%u: counting from 0", static_cast<unsigned>(len));
    return true;
  }
  *shutdown = (buf[5] & 1) != 0;
  if (last_ == RideEnd::None) {
    last_   = static_cast<RideEnd>(end);
    last_s_ = get32(buf + 6);
  }
  const uint64_t n = static_cast<uint64_t>(count_) + get32(buf + 10);
  count_           = static_cast<uint32_t>(to_i32(n));
  return true;
}

void Monitor::saved() {
  failed_ = false;
  wait_s_ = kCommitIntervalS;
}

bool Monitor::commit(clock::Now now) {
  tried_         = true;
  last_commit_s_ = now.mono_s;
  urgent_        = false;
  // Until this succeeds.
  const uint32_t again = failed_ ? wait_s_ * 2 : kRetryMinS;
  failed_ = true;
  wait_s_ = again < kCommitIntervalS ? again : kCommitIntervalS;
  if (unread_) {  // never over a record that may be sound
    bool stale;
    if (!load(&stale)) return false;
    dirty_ = dirty_ || stale != shutdown_;
    if (!dirty_) {
      saved();
      return true;
    }
  }
  uint8_t buf[kLen];
  std::memcpy(buf, kMagic, 4);
  buf[4] = kVersion;
  buf[5] = static_cast<uint8_t>(static_cast<uint8_t>(last_) << 1 | (shutdown_ ? 1 : 0));
  put32(buf + 6, last_s_);
  put32(buf + 10, count_);
  put32(buf + kLen - 4, storage::crc32(buf, kLen - 4));
  if (!be_.write(kKey, buf, sizeof buf)) {
    LOG_E(kTag, "write failed");
    return false;
  }
  dirty_ = false;
  saved();
  return true;
}

bool Monitor::flush(clock::Now now) { return !dirty_ || commit(now); }

// The ride-through history only. An outage or a shutdown in progress goes on.
bool Monitor::forget(clock::Now now, bool may_write) {
  unread_ = false;  // whatever it holds goes too
  count_ = last_s_ = 0;
  last_     = RideEnd::None;
  recorded_ = true;  // the outage in progress began before the reset
  dirty_    = true;
  if (timing_) publish(prev_, last_ms_);
  if (timing_ && (urgent_ || !may_write)) {  // the relays first: the next tick that may, writes it
    urgent_ = true;
    return true;
  }
  return commit(now);
}

// --- console ----------------------------------------------------------------------------

bool show(const View& v, size_t i, char* out, size_t cap) {
  auto tri = [](int8_t x) { return x < 0 ? "unknown" : x ? "yes" : "no"; };
  switch (i) {
    case 0:
      std::snprintf(out, cap, "mains present=%s absent_s=%d shutdown=%s", tri(v.mains),
                    static_cast<int>(v.mains_absent_s), tri(v.mains_loss_shutdown));
      return true;
    case 1:
      std::snprintf(out, cap, "ride-through last_s=%d end=%s count=%d",
                    static_cast<int>(v.last_ride_through_s),
                    v.last_ride_through_end == RideEnd::None ? "none" : wire(v.last_ride_through_end),
                    static_cast<int>(v.ride_throughs));
      return true;
    case 2:
      std::snprintf(out, cap, "enclosure=%.1f F vin=%.2f V", static_cast<double>(v.enclosure_f),
                    static_cast<double>(v.vin_v));
      return true;
    default: return false;
  }
}

}  // namespace aqualink::power

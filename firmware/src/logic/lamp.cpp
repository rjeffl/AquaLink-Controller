// SPDX-License-Identifier: MIT
//
// UV lamp hours, starts and age (FR-UV5). Task FW-21. Arduino-free.
//
// "lamp" layout, little-endian:
//   magic "AQLP" | version u8 | flags u8 | hours s u32 | starts u32 | epoch unix s i64 |
//   age s u32 | CRC-32 u32 over everything before it
// flags bit 0: the epoch is a `lamp_replaced` (or an entered date), not first boot.
// epoch 0: not yet stamped; the age alone counts days until the wall clock is known.

#include "logic/lamp.h"

#include <cstdio>
#include <cstring>

#include "log/log.h"

namespace aqualink::lamp {

namespace {

constexpr const char* kTag = "lamp";

constexpr uint8_t  kMagic[4]     = {'A', 'Q', 'L', 'P'};
constexpr uint8_t  kVersion      = 1;
constexpr size_t   kLen          = 4 + 1 + 1 + 4 + 4 + 8 + 4 + 4;
constexpr uint8_t  kFlagReplaced = 0x01;
constexpr uint32_t kDayS         = 86400;

void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}
uint64_t get64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

uint32_t sat_add(uint32_t a, uint32_t b) { return a > UINT32_MAX - b ? UINT32_MAX : a + b; }

}  // namespace

const char* wire(Status s) {
  switch (s) {
    case Status::Ok:      return "ok";
    case Status::Warning: return "warning";
    case Status::Alarm:   return "alarm";
  }
  return "ok";
}

const char* wire(LoadResult r) {
  switch (r) {
    case LoadResult::FirstBoot: return "first_boot";
    case LoadResult::Loaded:    return "loaded";
    case LoadResult::Corrupt:   return "corrupt";
  }
  return "corrupt";
}

Lamp::Lamp(const config::Config& cfg, storage::Backend& backend, alerts::AlertSink& alerts)
    : cfg_(cfg), be_(backend), alerts_(alerts) {}

LoadResult Lamp::begin(Now now, bool held) {
  started_       = true;
  start_unsaved_ = false;
  last_power_    = held;
  last_mono_s_   = held ? 0 : now.mono_s;  // held: on since before this boot's clock started
  last_commit_s_ = now.mono_s;
  status_        = Status::Ok;

  uint8_t    buf[kLen];
  size_t     len = 0;
  LoadResult res;
  if (be_.read(kKey, buf, sizeof buf, &len) && len == kLen &&
      std::memcmp(buf, kMagic, 4) == 0 && buf[4] == kVersion &&
      get32(buf + kLen - 4) == storage::crc32(buf, kLen - 4) &&
      (buf[5] & ~kFlagReplaced) == 0) {
    replaced_   = (buf[5] & kFlagReplaced) != 0;
    hours_s_    = get32(buf + 6);
    starts_     = get32(buf + 10);
    epoch_unix_ = static_cast<int64_t>(get64(buf + 14));
    age_s_      = get32(buf + 22);
    dirty_      = false;
    res         = LoadResult::Loaded;
    LOG_I(kTag, "loaded hours_s=%u starts=%u epoch=%lld age_s=%u replaced=%d",
          static_cast<unsigned>(hours_s_), static_cast<unsigned>(starts_),
          static_cast<long long>(epoch_unix_), static_cast<unsigned>(age_s_), replaced_);
  } else {
    // Nothing usable: count from now, as for a lamp of unknown age at cutover.
    res         = len == 0 ? LoadResult::FirstBoot : LoadResult::Corrupt;
    replaced_   = false;
    hours_s_    = 0;
    starts_     = 0;
    epoch_unix_ = now.unix_s;
    age_s_      = 0;
    dirty_      = true;
    if (res == LoadResult::Corrupt) {
      LOG_E(kTag, "record unreadable len=%u: counting from now", static_cast<unsigned>(len));
    } else {
      LOG_I(kTag, "no record: counting from first boot");
    }
  }

  syncWall(now);
  evaluate(now);
  if (dirty_) commit(now);
  return res;
}

void Lamp::accrue(bool uv_power, Now now) {
  const uint32_t dt = now.mono_s - last_mono_s_;  // monotonic never steps back
  last_mono_s_      = now.mono_s;
  if (dt != 0) {
    // Age always moves, so the record is always due at the cadence: a reset with the wall
    // clock unknown then loses no more age than hours.
    dirty_ = true;
    if (last_power_) hours_s_ = sat_add(hours_s_, dt);
    // Wall time can't place the epoch, or can't be read: the monotonic age carries days.
    if (epoch_unix_ == 0 || now.unix_s == 0) age_s_ = sat_add(age_s_, dt);
  }
  if (uv_power && !last_power_) {
    starts_        = sat_add(starts_, 1);
    dirty_         = true;
    start_unsaved_ = true;
  }
  last_power_ = uv_power;
}

void Lamp::syncWall(Now now) {
  if (now.unix_s == 0) return;
  if (epoch_unix_ == 0) {
    // First wall reading since a replacement made with the clock unknown: back-date.
    epoch_unix_ = now.unix_s - age_s_;
    dirty_      = true;
    LOG_I(kTag, "epoch back-dated to %lld by age_s=%u", static_cast<long long>(epoch_unix_),
          static_cast<unsigned>(age_s_));
    return;
  }
  // The wall clock owns days while it's known (contract §3.2). A wall time before the
  // epoch reads as age 0.
  const int64_t age = now.unix_s - epoch_unix_;
  age_s_ = age <= 0 ? 0 : age >= static_cast<int64_t>(UINT32_MAX) ? UINT32_MAX
                                                                  : static_cast<uint32_t>(age);
}

uint32_t Lamp::days(Now /*now*/) const { return age_s_ / kDayS; }

void Lamp::evaluate(Now now) {
  const uint32_t d     = days(now);
  const uint32_t warn  = cfg_.u32(config::Key::LampWarnD);
  const uint32_t alarm = cfg_.u32(config::Key::LampAlarmD);
  const Status   s     = d >= alarm ? Status::Alarm : d >= warn ? Status::Warning : Status::Ok;
  if (s == status_) return;
  status_ = s;
  if (s == Status::Ok) {
    alerts_.resolve(alerts::AlertId::LampAge, now);
    return;
  }
  char reason[alerts::kReasonCap];
  std::snprintf(reason, sizeof reason, "Lamp %u d, %s at %u d", static_cast<unsigned>(d),
                s == Status::Alarm ? "alarm" : "warning",
                static_cast<unsigned>(s == Status::Alarm ? alarm : warn));
  alerts_.raise(alerts::AlertId::LampAge,
                s == Status::Alarm ? alerts::Severity::Alarm : alerts::Severity::Warning, reason,
                now);
}

void Lamp::tick(bool uv_power, Now now) {
  if (!started_) begin(now);
  accrue(uv_power, now);
  syncWall(now);
  evaluate(now);
  if (dirty_ && (start_unsaved_ || now.mono_s - last_commit_s_ >= kCommitIntervalS)) commit(now);
}

bool Lamp::replaced(Now now) {
  accrue(last_power_, now);
  hours_s_    = 0;
  starts_     = 0;
  epoch_unix_ = now.unix_s;  // 0: back-dated once the wall clock is known
  age_s_      = 0;
  replaced_   = true;
  dirty_      = true;
  LOG_I(kTag, "lamp replaced epoch=%lld", static_cast<long long>(epoch_unix_));
  evaluate(now);
  return commit(now);
}

bool Lamp::forget(Now now) {
  accrue(last_power_, now);
  hours_s_    = 0;
  starts_     = 0;
  epoch_unix_ = now.unix_s;
  age_s_      = 0;
  replaced_   = false;
  dirty_      = true;
  LOG_I(kTag, "lamp record forgotten: counting from now");
  evaluate(now);
  return commit(now);
}

bool Lamp::enterReplaced(int64_t replaced_unix_s, uint32_t hours_s, Now now) {
  if (replaced_unix_s < clock::kMinPlausibleUnix || now.unix_s == 0 ||
      replaced_unix_s > now.unix_s) {
    LOG_W(kTag, "enter rejected ts=%lld now=%lld", static_cast<long long>(replaced_unix_s),
          static_cast<long long>(now.unix_s));
    return false;
  }
  accrue(last_power_, now);
  hours_s_    = hours_s;
  starts_     = 0;
  epoch_unix_ = replaced_unix_s;
  replaced_   = true;
  dirty_      = true;
  syncWall(now);
  LOG_I(kTag, "lamp date entered epoch=%lld hours_s=%u", static_cast<long long>(epoch_unix_),
        static_cast<unsigned>(hours_s_));
  evaluate(now);
  commit(now);
  return true;
}

bool Lamp::flush(Now now) {
  if (!started_) return true;
  accrue(last_power_, now);
  if (!dirty_) return true;
  return commit(now);
}

bool Lamp::commit(Now now) {
  uint8_t buf[kLen];
  std::memcpy(buf, kMagic, 4);
  buf[4] = kVersion;
  buf[5] = replaced_ ? kFlagReplaced : 0;
  put32(buf + 6, hours_s_);
  put32(buf + 10, starts_);
  put64(buf + 14, static_cast<uint64_t>(epoch_unix_));
  put32(buf + 22, age_s_);
  put32(buf + kLen - 4, storage::crc32(buf, kLen - 4));
  last_commit_s_ = now.mono_s;  // a failure retries after the interval too
  start_unsaved_ = false;
  if (be_.write(kKey, buf, sizeof buf)) {
    dirty_ = false;
    ++commits_;
    return true;
  }
  ++write_failures_;
  LOG_E(kTag, "write failed");
  return false;
}

View Lamp::view(Now now) const {
  View v{};
  v.hours_s         = hours_s_;
  v.lamp_h_tenths   = hours_s_ / 360;
  v.lamp_d          = days(now);
  v.replaced_unix_s = replaced_ ? epoch_unix_ : 0;
  v.status          = status_;
  v.starts          = starts_;
  v.replaced        = replaced_;
  return v;
}

}  // namespace aqualink::lamp

// SPDX-License-Identifier: MIT
//
// Relay state through a warm reset (FR-A8). Task FW-23. Arduino-free. SAFETY-CRITICAL: read the
// header before changing anything here.
//
// Slot layout, little-endian:
//   0 magic "AQWR" | 4 version u8 | 5 sequence u32 | 9 flags u16 | 11 uv mode u8 |
//   12 valve mode u8 | 13 uv_reset u8 | 14 valve_reset u8 | 15 latches u8 |
//   16 crash ages 2 x u32 | 24 uv_on_s u32 | 28 branch_live_s u32 | 32 powered_s u32 |
//   36 opened_s u32 | 40 open_hold_s u16 | 42 spares u8 | 43 panel lock u8 | 44 CRC-32 u32 over
//   bytes 0-43
// Version 2 (FW-26) added the spare relays. Version 3 (FW-27) added the panel hold, the test flag
// and the interlock_fault latch. Version 4 (FW-30) replaced the hold with the panel lock. Version 5
// (FW-30, after review) added the two flags for an off and a close that flash may not have.
// Any change of layout or meaning needs a new version: the next boot then reads `no_record`.

#include "logic/warm_reset.h"

#include <cstring>

#include "logic/spare_io.h"
#include "storage/nvs_store.h"

namespace aqualink::warm {

namespace {

using config::UvReset;
using config::ValveReset;
using interlock::Carry;
using interlock::UvMode;
using interlock::ValveMode;

constexpr uint8_t kMagic[4] = {'A', 'Q', 'W', 'R'};
constexpr uint8_t kVersion  = 5;
constexpr size_t  kCrcAt    = kSlotLen - 4;

// Flag bits, in this order.
bool Carry::* const kFlags[] = {
    &Carry::uv_power,   &Carry::valve_relay, &Carry::request_active, &Carry::closed_by_cmd,
    &Carry::seen_ready, &Carry::not_ready,   &Carry::branch_live,    &Carry::powered,
    &Carry::power_seen, &Carry::close_unsure, &Carry::testing,
    &Carry::uv_kept_off, &Carry::valve_kept_shut};
constexpr unsigned kForceOffBit = sizeof kFlags / sizeof kFlags[0];

void put(uint8_t* p, uint32_t v, int n) {
  for (int i = 0; i < n; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get(const uint8_t* p, int n) {
  uint32_t v = 0;
  for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

bool valid(const uint8_t* s) {
  return std::memcmp(s, kMagic, 4) == 0 && s[4] == kVersion &&
         get(s + kCrcAt, 4) == storage::crc32(s, kCrcAt) &&
         get(s + 9, 2) < (2u << kForceOffBit) && s[11] <= static_cast<uint8_t>(UvMode::Auto) &&
         s[12] <= static_cast<uint8_t>(ValveMode::Auto) &&
         s[13] <= static_cast<uint8_t>(UvReset::Hold) &&
         s[14] <= static_cast<uint8_t>(ValveReset::Hold) && s[15] < 1u << storage::kLatchCount &&
         (s[42] & ~spare::kRelayBits) == 0 &&
         s[43] <= 1;
}

// The newest valid slot, or -1.
int newest(const uint8_t* mem) {
  const bool a = valid(mem), b = valid(mem + kSlotLen);
  if (a && b) return get(mem + 5, 4) > get(mem + kSlotLen + 5, 4) ? 0 : 1;
  return a ? 0 : b ? 1 : -1;
}

// What's true of the relays once they're all off.
void all_off(Carry* c) {
  // The warning survives a second reset before begin() can raise it (FR-V10).
  const bool unsure = c->close_unsure || (c->valve_relay && c->open_hold_s > 0);
  const bool locked  = c->locked;   // FR-A10: no reset removes it
  const bool testing = c->testing;  // for begin() to record
  const bool off     = c->uv_kept_off;      // FR-A10: nor these
  const bool shut    = c->valve_kept_shut;
  *c                 = Carry{};
  c->close_unsure    = unsure;
  c->locked          = locked;
  c->testing         = testing;
  c->uv_kept_off     = off;
  c->valve_kept_shut = shut;
}

}  // namespace

const char* wire(Reason r) {
  switch (r) {
    case Reason::ColdBoot:     return "cold_boot";
    case Reason::NoRecord:     return "no_record";
    case Reason::Mismatch:     return "mismatch";
    case Reason::Latched:      return "latched";
    case Reason::NotValidated: return "not_validated";
    case Reason::CrashLoop:    return "crash_loop";
    case Reason::None:         break;
  }
  return "";
}
const char* wire(UvDid v) { return v == UvDid::Held ? "held" : "off"; }
const char* wire(ValveDid v) {
  switch (v) {
    case ValveDid::Reopening: return "reopening";
    case ValveDid::Reopened:  return "reopened";
    case ValveDid::Held:      return "held";
    case ValveDid::Closed:    break;
  }
  return "closed";
}

bool load(const uint8_t* mem, Record* out) {
  const int slot = newest(mem);
  if (slot < 0) return false;
  const uint8_t* s = mem + static_cast<size_t>(slot) * kSlotLen;
  Record         r;
  const uint32_t flags = get(s + 9, 2);
  for (unsigned i = 0; i < kForceOffBit; ++i) r.carry.*kFlags[i] = (flags >> i & 1u) != 0;
  r.force_off           = (flags >> kForceOffBit & 1u) != 0;
  r.carry.uv_mode       = static_cast<UvMode>(s[11]);
  r.carry.valve_mode    = static_cast<ValveMode>(s[12]);
  r.uv_reset            = static_cast<UvReset>(s[13]);
  r.valve_reset         = static_cast<ValveReset>(s[14]);
  r.latches             = s[15];
  r.crash_age_s[0]      = get(s + 16, 4);
  r.crash_age_s[1]      = get(s + 20, 4);
  r.carry.uv_on_s       = get(s + 24, 4);
  r.carry.branch_live_s = get(s + 28, 4);
  r.carry.powered_s     = get(s + 32, 4);
  r.carry.opened_s      = get(s + 36, 4);
  r.carry.open_hold_s   = static_cast<uint16_t>(get(s + 40, 2));
  r.spares              = s[42];
  r.carry.locked        = s[43] != 0;
  *out                  = r;
  return true;
}

void save(uint8_t* mem, const Record& r) {
  const int      last = newest(mem);
  const uint32_t seq  = last < 0 ? 1 : get(mem + static_cast<size_t>(last) * kSlotLen + 5, 4) + 1;
  uint8_t        s[kSlotLen] = {};
  std::memcpy(s, kMagic, 4);
  s[4] = kVersion;
  put(s + 5, seq, 4);
  uint32_t flags = r.force_off ? 1u << kForceOffBit : 0u;
  for (unsigned i = 0; i < kForceOffBit; ++i) flags |= r.carry.*kFlags[i] ? 1u << i : 0u;
  put(s + 9, flags, 2);
  s[11] = static_cast<uint8_t>(r.carry.uv_mode);
  s[12] = static_cast<uint8_t>(r.carry.valve_mode);
  s[13] = static_cast<uint8_t>(r.uv_reset);
  s[14] = static_cast<uint8_t>(r.valve_reset);
  s[15] = r.latches;
  put(s + 16, r.crash_age_s[0], 4);
  put(s + 20, r.crash_age_s[1], 4);
  put(s + 24, r.carry.uv_on_s, 4);
  put(s + 28, r.carry.branch_live_s, 4);
  put(s + 32, r.carry.powered_s, 4);
  put(s + 36, r.carry.opened_s, 4);
  put(s + 40, r.carry.open_hold_s, 2);
  s[42] = r.spares & spare::kRelayBits;
  s[43] = r.carry.locked ? 1 : 0;
  put(s + kCrcAt, storage::crc32(s, kCrcAt), 4);
  std::memcpy(mem + (last == 0 ? kSlotLen : 0), s, kSlotLen);
}

void age(uint32_t (&crash_age_s)[kPriorCrashes], uint32_t s) {
  for (uint32_t& a : crash_age_s) {
    if (a != kNoCrash) a = a > kCrashWindowS || s > kCrashWindowS - a ? kNoCrash : a + s;
  }
}

void drop(Boot* b, Reason why) {
  b->start.hold_uv    = false;
  b->start.hold_valve = false;
  b->start.resume     = false;
  b->hold_spares      = 0;
  b->record.spares    = 0;
  b->reason           = why;
  // From the state before the reset, not the record: that may already show the valve closed.
  b->record.carry = b->start.carry;
  all_off(&b->record.carry);
}

Boot decide(const Record* rec, Kind kind, const Latches& on) {
  Boot b;
  if (rec != nullptr) {
    b.record           = *rec;
    b.record.force_off = false;
    b.start.carry      = rec->carry;  // a cold boot still needs it for the early-close warning
  }

  // Even after a chip reset: a brownout can leave the record, and flash may not have the latch
  // (FR-UV7). begin() sets what flash lacks, and clears nothing.
  if (rec != nullptr) b.start.latches = rec->latches;

  if (kind == Kind::Cold) {
    b.record.crash_age_s[0] = b.record.crash_age_s[1] = kNoCrash;
    drop(&b, Reason::ColdBoot);
    return b;
  }

  size_t crashes = 0;
  if (kind == Kind::Crash) {
    crashes = 1;
    age(b.record.crash_age_s, 0);
    for (uint32_t a : b.record.crash_age_s) crashes += a != kNoCrash ? 1 : 0;
    b.record.crash_age_s[1] = b.record.crash_age_s[0];
    b.record.crash_age_s[0] = 0;
  }
  if (rec == nullptr) {
    drop(&b, Reason::NoRecord);
    return b;
  }
  if (crashes > kPriorCrashes) {
    b.start.crash_loop = true;
    drop(&b, Reason::CrashLoop);
    // begin() turns both modes off, until a command.
    b.record.carry.uv_kept_off = b.record.carry.valve_kept_shut = true;
    return b;
  }
  const Carry& c       = rec->carry;
  const bool   keep_uv = rec->uv_reset == UvReset::Hold && c.uv_power;
  if (rec->force_off) {
    drop(&b, Reason::NotValidated);
    return b;
  }
  if (!on.ok || on.spares != rec->spares || on.uv_on != c.uv_power ||
      on.valve_on != c.valve_relay) {
    const bool any = keep_uv || on.uv_on || on.valve_on || rec->spares != 0 || on.spares != 0;
    drop(&b, any ? Reason::Mismatch : Reason::None);
    return b;
  }
  if (!keep_uv) {
    // The Viqua contact drops the valve's 12 V with UV off, so the valve closes too.
    drop(&b, Reason::None);
    b.hold_spares = b.record.spares = rec->spares;
    return b;
  }

  b.hold_spares       = rec->spares;
  b.start.hold_uv     = true;
  b.reason            = Reason::None;
  const bool opening  = (c.valve_relay || c.request_active) && c.valve_mode != ValveMode::Closed;
  const bool may_hold = rec->valve_reset == ValveReset::Hold && c.valve_relay;
  const bool may_open = rec->valve_reset != ValveReset::Close && opening;
  if (rec->latches != 0) {
    if (may_hold || may_open) b.reason = Reason::Latched;
  } else {
    // A planned close that was waiting (FR-V10) holds too, and carries on.
    b.start.hold_valve = may_hold;
    b.start.resume     = may_open;
  }

  // What a second reset before the first tick must find.
  Carry& n = b.record.carry;
  if (!b.start.hold_valve) {
    n.close_unsure = c.close_unsure || (c.valve_relay && c.open_hold_s > 0);
    n.valve_relay = n.powered = n.power_seen = false;
    n.powered_s = n.opened_s = 0;
    n.open_hold_s            = 0;
  }
  // In auto the valve opens again by itself, whatever `valve_reset` says (contract §4.0).
  n.request_active = b.start.resume;
  if (!b.start.resume && n.valve_mode == ValveMode::OpenRequest) n.valve_mode = ValveMode::Closed;
  return b;
}

}  // namespace aqualink::warm

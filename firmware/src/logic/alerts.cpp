// SPDX-License-Identifier: MIT
//
// Alert registry and health roll-up (FR-D6, FR-D7; contract §5). Task FW-04. Arduino-free.

#include "logic/alerts.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "log/log.h"

namespace aqualink::alerts {
namespace {

constexpr const char* kTag = "alert";

using C = AlertClass;
using S = Severity;

// Indexed by AlertId; order matches the enum.
constexpr AlertInfo kInfo[kAlertCount] = {
    // 1A
    {"uv_fault", "UV fault", C::Safety, S::Alarm, false},
    {"uv_sense_fault", "UV sense fault", C::Safety, S::Alarm, false},
    {"valve_circuit_fault", "Valve circuit fault", C::Safety, S::Alarm, false},
    {"valve_branch_fault", "Valve branch fault", C::Safety, S::Alarm, false},
    {"lamp_age", "UV lamp age", C::Info, S::Warning, false},
    {"unexpected_reset", "Unexpected reset", C::Info, S::Warning, false},
    {"config_reset", "Config reset", C::Info, S::Warning, false},
    // 1B
    {"pressure_sensor_p1", "P1 sensor", C::Info, S::Alarm, false},
    {"pressure_sensor_p2", "P2 sensor", C::Info, S::Warning, false},
    {"transducer_rail", "Transducer rail", C::Info, S::Alarm, false},
    {"modbus_comm", "Modbus comms", C::Info, S::Alarm, false},
    {"low_pressure", "Low pressure", C::Info, S::Warning, false},
    {"pressure_switch_tripped", "Pressure switch tripped", C::Info, S::Alarm, false},
    // 2 (log-only in Phase 2 where the catalog says "2 → 3")
    {"ct_fault", "CT fault", C::Info, S::Alarm, false},
    {"pump_start_degraded", "Pump start degraded", C::Info, S::Warning, true},
    {"pump_short_cycle", "Pump short cycle", C::Info, S::Warning, true},
    {"pump_dry_run", "Pump dry run", C::Info, S::Alarm, true},
    {"pump_overload", "Pump overload", C::Info, S::Alarm, true},
    {"generator_fail", "Generator fail", C::Info, S::Alarm, false},
    {"mains_loss_shutdown", "Mains-loss shutdown", C::Info, S::Alarm, false},
    {"freeze_risk", "Freeze risk", C::Info, S::Alarm, false},
    {"unmetered_draw", "Unmetered draw", C::Info, S::Warning, true},
    {"pressure_decay", "Pressure decay", C::Info, S::Warning, true},
    {"away_decay", "Away decay", C::Info, S::Warning, true},
    // Contract revision 10, 1A
    {"valve_close_unconfirmed", "Valve close unsure", C::Info, S::Warning, false},
    // Contract revision 14, 1A
    {"interlock_fault", "Interlock fault", C::Safety, S::Alarm, false},
    // Contract revision 15, 1A
    {"save_failed", "Save failed", C::Info, S::Warning, false},
    // Contract revision 10, 2
    {"uv_chamber_hot", "UV chamber hot", C::Info, S::Warning, false},
    {"temp_probe", "Temperature probe", C::Info, S::Warning, false},
};

static_assert(sizeof(kInfo) / sizeof(kInfo[0]) == kAlertCount, "one AlertInfo per AlertId");

bool is_safety(AlertId id) { return info(id).cls == AlertClass::Safety; }

void copy_reason(char (&dst)[kReasonCap], const char* src) {
  std::snprintf(dst, kReasonCap, "%s", src ? src : "");
}

const char* src_name(AckSource s) { return s == AckSource::Panel ? "panel" : "remote"; }

}  // namespace

const AlertInfo& info(AlertId id) {
  size_t i = static_cast<size_t>(id);
  return kInfo[i < kAlertCount ? i : 0];
}

const char* wire(AlertClass c) { return c == AlertClass::Safety ? "safety" : "info"; }
const char* wire(Severity s) { return s == Severity::Alarm ? "alarm" : "warning"; }
const char* wire(Rollup r) {
  switch (r) {
    case Rollup::Fault: return "fault";
    case Rollup::Attention: return "attention";
    default: return "ok";
  }
}

bool parse_id(const char* wire_id, AlertId* out) {
  if (!wire_id) return false;
  for (size_t i = 0; i < kAlertCount; ++i) {
    if (std::strcmp(kInfo[i].wire_id, wire_id) == 0) {
      *out = static_cast<AlertId>(i);
      return true;
    }
  }
  return false;
}

int rank(const AlertRecord& r) {
  if (r.log_only) return 3;
  if (is_safety(r.id)) return 0;
  if (r.severity == Severity::Alarm && !r.acked) return 1;  // active or not (§5.3)
  return 2;
}

AlertRegistry::AlertRegistry() {
  for (size_t i = 0; i < kAlertCount; ++i) {
    slots_[i]    = Slot{};
    log_only_[i] = kInfo[i].log_only;
  }
}

void AlertRegistry::notify() { ++notify_seq_; }

void AlertRegistry::unlist(AlertId id) {
  slot(id).listed = false;
  changed();
}

void AlertRegistry::raise(AlertId id, Severity sev, const char* reason, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount) return;
  if (suppressed_[static_cast<size_t>(id)] && !is_safety(id)) return;
  if (is_safety(id)) sev = Severity::Alarm;
  Slot&        s   = slot(id);
  AlertRecord& r   = s.rec;
  const char*  wid = info(id).wire_id;

  if (!s.listed) {
    s.listed        = true;
    r               = AlertRecord{};
    r.id            = id;
    r.severity      = sev;
    r.active        = true;
    r.acked         = false;
    r.log_only      = log_only_[static_cast<size_t>(id)];
    r.raised_mono_s = now.mono_s;
    r.raised_unix_s = now.unix_s;
    r.last_mono_s   = now.mono_s;
    r.last_unix_s   = now.unix_s;
    r.count         = 1;
    copy_reason(r.reason, reason);
    changed();
    if (!r.log_only) notify();
    LOG_W(kTag, "raise id=%s sev=%s log_only=%d reason=\"%s\"", wid, wire(sev), r.log_only,
          r.reason);
    observe(AlertChange::Raised, r, now);
    return;
  }

  // Already listed: fold into the record without notifying (FR-D7 rate limit), unless the
  // severity rises. A rise needs a fresh ack.
  const bool rise = sev == Severity::Alarm && r.severity == Severity::Warning;
  r.active        = true;
  r.last_mono_s   = now.mono_s;
  r.last_unix_s   = now.unix_s;
  if (r.count < UINT16_MAX) ++r.count;
  copy_reason(r.reason, reason);
  if (rise) {
    r.severity = Severity::Alarm;
    r.acked    = false;
    if (!r.log_only) notify();
    LOG_W(kTag, "raise id=%s sev=alarm rise=1 count=%u reason=\"%s\"", wid, r.count, r.reason);
    observe(AlertChange::Rose, r, now);
  } else {
    LOG_D(kTag, "fold id=%s count=%u", wid, r.count);
  }
  changed();
}

void AlertRegistry::resolve(AlertId id, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount) return;
  Slot& s = slot(id);
  if (!s.listed || !s.rec.active) return;
  s.rec.active = false;
  LOG_I(kTag, "resolve id=%s", info(id).wire_id);
  observe(AlertChange::Resolved, s.rec, now);
  if (s.rec.acked) {
    unlist(id);  // acked and no longer active: leaves the list (§5.2)
  } else {
    changed();
  }
}

void AlertRegistry::clearSafety(AlertId id, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount || !is_safety(id)) return;
  if (!slot(id).listed) return;
  LOG_I(kTag, "clear id=%s src=panel", info(id).wire_id);
  observe(AlertChange::Cleared, slot(id).rec, now);
  unlist(id);
}

AckResult AlertRegistry::ack(AlertId id, AckSource src, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount) return AckResult::NotListed;
  Slot& s = slot(id);
  if (!s.listed) return AckResult::NotListed;
  if (is_safety(id)) {
    LOG_W(kTag, "ack refused id=%s src=%s: clear at the panel", info(id).wire_id,
          src_name(src));
    return AckResult::RequiresPanel;
  }
  if (s.rec.acked) return AckResult::Ok;
  s.rec.acked = true;
  LOG_I(kTag, "ack id=%s src=%s", info(id).wire_id, src_name(src));
  observe(AlertChange::Acked, s.rec, now);
  if (!s.rec.active) {
    unlist(id);
  } else {
    changed();
  }
  return AckResult::Ok;
}

size_t AlertRegistry::ackAllInfo(AckSource src, Now now, bool log_only_too) {
  size_t n = 0;
  for (size_t i = 0; i < kAlertCount; ++i) {
    AlertId id = static_cast<AlertId>(i);
    if (!slots_[i].listed || is_safety(id) || slots_[i].rec.acked) continue;
    if (slots_[i].rec.log_only && !log_only_too) continue;
    if (ack(id, src, now) == AckResult::Ok) ++n;
  }
  return n;
}

void AlertRegistry::restoreSafety(AlertId id, int64_t raised_unix_s, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount || !is_safety(id)) return;
  Slot& s = slot(id);
  if (s.listed) return;
  raise(id, Severity::Alarm, "Latched before reboot", now);
  s.rec.raised_unix_s = raised_unix_s;
}

bool AlertRegistry::setLogOnly(AlertId id, bool log_only) {
  if (static_cast<size_t>(id) >= kAlertCount || is_safety(id)) return false;
  size_t i = static_cast<size_t>(id);
  if (log_only_[i] == log_only) return true;
  log_only_[i] = log_only;
  if (slots_[i].listed) {
    slots_[i].rec.log_only = log_only;
    changed();
    if (!log_only && slots_[i].rec.active && !slots_[i].rec.acked) notify();
  }
  return true;
}

bool AlertRegistry::logOnly(AlertId id) const {
  size_t i = static_cast<size_t>(id);
  return i < kAlertCount && log_only_[i];
}

bool AlertRegistry::setSuppressed(AlertId id, bool suppressed, Now now) {
  if (static_cast<size_t>(id) >= kAlertCount || is_safety(id)) return false;
  size_t i = static_cast<size_t>(id);
  if (suppressed_[i] == suppressed) return true;
  suppressed_[i] = suppressed;
  if (suppressed && slots_[i].listed) {
    LOG_I(kTag, "withdraw id=%s", info(id).wire_id);
    if (slots_[i].rec.active) {
      slots_[i].rec.active = false;
      observe(AlertChange::Resolved, slots_[i].rec, now);
    }
    unlist(id);
  }
  return true;
}

bool AlertRegistry::suppressed(AlertId id) const {
  size_t i = static_cast<size_t>(id);
  return i < kAlertCount && suppressed_[i];
}

Rollup AlertRegistry::rollup() const {
  Rollup out = Rollup::Ok;
  for (const Slot& s : slots_) {
    if (!s.listed) continue;
    switch (rank(s.rec)) {
      case 0:
      case 1: return Rollup::Fault;
      case 2: out = Rollup::Attention; break;
      default: break;  // log-only
    }
  }
  return out;
}

size_t AlertRegistry::listedCount() const {
  size_t n = 0;
  for (const Slot& s : slots_) n += s.listed ? 1 : 0;
  return n;
}

size_t AlertRegistry::shownCount() const {
  size_t n = 0;
  for (const Slot& s : slots_) n += s.listed && !s.rec.log_only ? 1 : 0;
  return n;
}

size_t AlertRegistry::toClearCount() const {
  size_t n = 0;
  for (const Slot& s : slots_) n += s.listed && !s.rec.log_only && !s.rec.acked ? 1 : 0;
  return n;
}

bool AlertRegistry::listed(AlertId id) const {
  size_t i = static_cast<size_t>(id);
  return i < kAlertCount && slots_[i].listed;
}

namespace {
// True if a sorts before b: most severe first, then newest first, then catalog order.
bool before(const AlertRecord& a, const AlertRecord& b) {
  int ra = rank(a), rb = rank(b);
  if (ra != rb) return ra < rb;
  if (a.last_mono_s != b.last_mono_s) return a.last_mono_s > b.last_mono_s;
  return static_cast<uint8_t>(a.id) < static_cast<uint8_t>(b.id);
}
}  // namespace

size_t AlertRegistry::snapshot(AlertRecord* out, size_t max) const {
  // At most kAlertCount entries: insertion sort into a local list.
  const AlertRecord* order[kAlertCount];
  size_t             n = 0;
  for (const Slot& s : slots_) {
    if (!s.listed) continue;
    size_t j = n++;
    while (j > 0 && before(s.rec, *order[j - 1])) {
      order[j] = order[j - 1];
      --j;
    }
    order[j] = &s.rec;
  }
  if (out) {
    for (size_t i = 0; i < n && i < max; ++i) out[i] = *order[i];
  }
  return n;
}

size_t AlertRegistry::rollupReason(char* out, size_t cap) const {
  if (!out || cap == 0) return 0;
  AlertRecord first;
  if (rollup() == Rollup::Ok || snapshot(&first, 1) == 0) {
    std::snprintf(out, cap, "OK");
    return std::strlen(out);
  }
  // "Not ready ..." reads as "UV fault latched: not ready ...". A leading capital followed
  // by lower case is a sentence start; "P1 11.4 psi" keeps its case.
  char reason[kReasonCap];
  std::memcpy(reason, first.reason, kReasonCap);
  if (std::isupper(static_cast<unsigned char>(reason[0])) &&
      std::islower(static_cast<unsigned char>(reason[1]))) {
    reason[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(reason[0])));
  }
  const AlertInfo& ai     = info(first.id);
  const bool       safety = ai.cls == AlertClass::Safety;
  if (reason[0] == '\0') {
    std::snprintf(out, cap, "%s%s", ai.title, safety ? " latched. Clear at the panel" : "");
  } else {
    std::snprintf(out, cap, "%s%s: %s%s", ai.title, safety ? " latched" : "", reason,
                  safety ? ". Clear at the panel" : "");
  }
  return std::strlen(out);
}

}  // namespace aqualink::alerts

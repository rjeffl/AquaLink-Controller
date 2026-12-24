// SPDX-License-Identifier: MIT
//
// Alert registry and health roll-up (FR-D6, FR-D7, FR-UI2 trigger; contract §5). Task FW-04.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). No heap: one slot per alert ID.
//
// Producers (interlock, pressure, pump, power, diagnostics) see only AlertSink, so they can
// be built and tested against a fake. The logic task owns the AlertRegistry; comms and ui
// read it through snapshot(), rollup() and rollupReason().
//
// Safety alerts (contract §5.4 class `safety`) leave the list only through clearSafety(),
// which the interlock calls after the panel's confirm-guarded clear resets its own latch
// (FR-UI3, FR-A6). ack() never removes one, whatever the source.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"

namespace aqualink::alerts {

// Never renumber: values index static tables and are stored in the event ring. An ID added
// after contract revision 9 goes at the end, whatever its place in §5.4.
enum class AlertId : uint8_t {
  // 1A
  UvFault, UvSenseFault, ValveCircuitFault, ValveBranchFault,
  LampAge, UnexpectedReset, ConfigReset,
  // 1B
  PressureSensorP1, PressureSensorP2, TransducerRail, ModbusComm,
  LowPressure, PressureSwitchTripped,
  // 2. FreezeRisk has the number of `enclosure_freeze`, which nothing ever raised
  CtFault, PumpStartDegraded, PumpShortCycle, PumpDryRun, PumpOverload,
  GeneratorFail, MainsLossShutdown, FreezeRisk, UnmeteredDraw, PressureDecay, AwayDecay,
  // Added by contract revision 10 (1A)
  ValveCloseUnconfirmed,
  // Added by contract revision 14 (1A)
  InterlockFault,
  // Added by contract revision 15 (1A)
  SaveFailed,
  // Added by contract revision 10, in firmware since FW-33 (2)
  UvChamberHot, TempProbe,
  Count
};

inline constexpr size_t kAlertCount = static_cast<size_t>(AlertId::Count);

enum class AlertClass : uint8_t { Safety, Info };
enum class Severity   : uint8_t { Warning, Alarm };
enum class Rollup     : uint8_t { Ok, Attention, Fault };
enum class AckSource  : uint8_t { Panel, Remote };
// RequiresPanel: a safety alert, which only the panel clear removes (through the interlock).
enum class AckResult  : uint8_t { Ok, NotListed, RequiresPanel };

// Time as the producer saw it, from FW-02's clock.
using Now = clock::Now;

// Static facts per ID (contract §5.4).
struct AlertInfo {
  const char* wire_id;           // "uv_fault"
  const char* title;             // "UV fault", leads the roll-up reason
  AlertClass  cls;
  Severity    default_severity;  // severity a producer usually raises first
  bool        log_only;          // default: true for the Phase 2 "2 → 3" set
};
const AlertInfo& info(AlertId id);

const char* wire(AlertClass c);  // "safety" | "info"
const char* wire(Severity s);    // "warning" | "alarm"
const char* wire(Rollup r);      // "ok" | "attention" | "fault"
// Parses a wire ID such as "lamp_age". False, and *out unchanged, for anything else.
bool parse_id(const char* wire_id, AlertId* out);

inline constexpr size_t kReasonCap = 64;  // 63 bytes + NUL (contract §5.1)

struct AlertRecord {
  AlertId  id;
  Severity severity;       // the highest raised into this record
  bool     active;
  bool     acked;
  bool     log_only;
  uint32_t raised_mono_s;
  int64_t  raised_unix_s;  // 0 = unknown
  uint32_t last_mono_s;
  int64_t  last_unix_s;    // 0 = unknown
  uint16_t count;          // raises folded into this record, saturating
  char     reason[kReasonCap];
};

// What producers depend on.
class AlertSink {
 public:
  virtual ~AlertSink() = default;
  // Condition started (or is still present). A safety ID is always raised as Alarm.
  virtual void raise(AlertId id, Severity sev, const char* reason, Now now) = 0;
  // Condition ended. The record stays listed (latched).
  virtual void resolve(AlertId id, Now now) = 0;
  // The interlock only, after the panel clear resets its own latch. Removes the record.
  virtual void clearSafety(AlertId id, Now now) = 0;
  // The interlock only, at boot: re-lists a persisted safety latch (contract §5.2).
  // Ignored for info IDs and for an ID already listed.
  virtual void restoreSafety(AlertId id, int64_t raised_unix_s, Now now) = 0;
};

// Told of each change to the list that the event ring keeps (FR-A2, FW-11). Folded raises
// aren't reported. Called on the logic task, inside the registry call: it must not block or
// call back into the registry.
enum class AlertChange : uint8_t { Raised, Rose, Resolved, Acked, Cleared };
class AlertObserver {
 public:
  virtual ~AlertObserver() = default;
  virtual void onAlert(AlertChange change, const AlertRecord& rec, Now now) = 0;
};

class AlertRegistry : public AlertSink {
 public:
  AlertRegistry();

  void setObserver(AlertObserver* o) { observer_ = o; }

  void raise(AlertId id, Severity sev, const char* reason, Now now) override;
  void resolve(AlertId id, Now now) override;
  void clearSafety(AlertId id, Now now) override;

  // Info alerts: acked; removed if no longer active. Safety alerts: RequiresPanel, no change.
  AckResult ack(AlertId id, AckSource src, Now now);
  // Acks every listed info alert, or only those that notify. Returns how many changed.
  size_t ackAllInfo(AckSource src, Now now, bool log_only_too = true);

  void restoreSafety(AlertId id, int64_t raised_unix_s, Now now) override;

  // Log-only mode (logic/features sets it from the configuration). False, and nothing changes,
  // for a safety ID. Turning it off notifies if the alert is listed, active and unacked.
  bool setLogOnly(AlertId id, bool log_only);
  bool logOnly(AlertId id) const;

  // FR-C8: a feature the alert needs is `off`. Its raises are dropped, and a record already
  // listed leaves the list. False, and nothing changes, for a safety ID.
  bool setSuppressed(AlertId id, bool suppressed, Now now);
  bool suppressed(AlertId id) const;

  Rollup rollup() const;
  // "OK", or the first listed record's line: "<title>: <reason>", or for a safety record
  // "<title> latched: <reason>. Clear at the panel". Returns the length written.
  size_t rollupReason(char* out, size_t cap) const;
  // FR-UI2: a fault brings the panel back to the overview.
  bool forceAlertPage() const { return rollup() == Rollup::Fault; }

  // Bumps on every event that should notify: a new record, or a severity rise. Folded
  // raises (the FR-D7 rate limit) and log-only records don't bump it. Comms and the
  // display compare it with the value they last saw.
  uint32_t notifySeq() const { return notify_seq_; }
  // Bumps on any change to the list, for publishing state/health on change.
  uint32_t changeSeq() const { return change_seq_; }

  size_t listedCount() const;
  // Without the log-only ones: all of them, and those a panel clear would act on (FR-UI3).
  size_t shownCount() const;
  size_t toClearCount() const;
  bool   listed(AlertId id) const;
  // Listed records ordered per contract §3.1: most severe first, then newest first.
  // Copies up to `max`; returns the total listed.
  size_t snapshot(AlertRecord* out, size_t max) const;

 private:
  struct Slot {
    bool        listed;
    AlertRecord rec;
  };
  Slot&       slot(AlertId id) { return slots_[static_cast<size_t>(id)]; }
  const Slot& slot(AlertId id) const { return slots_[static_cast<size_t>(id)]; }
  void        unlist(AlertId id);
  void        notify();
  void        changed() { ++change_seq_; }
  void        observe(AlertChange c, const AlertRecord& r, Now now) {
    if (observer_ != nullptr) observer_->onAlert(c, r, now);
  }

  Slot     slots_[kAlertCount];
  bool     log_only_[kAlertCount];
  bool     suppressed_[kAlertCount] = {};
  uint32_t notify_seq_ = 0;
  uint32_t change_seq_ = 0;
  AlertObserver* observer_ = nullptr;
};

// Sort rank for the list (lower first). Exposed for tests.
int rank(const AlertRecord& r);

}  // namespace aqualink::alerts

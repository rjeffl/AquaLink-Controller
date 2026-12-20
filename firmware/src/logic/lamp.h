// SPDX-License-Identifier: MIT
//
// UV lamp hours, starts and age (FR-UV5; contract §3.2, §4.4 `lamp_replaced`, §5.4
// `lamp_age`). Task FW-21.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The `logic` task calls tick() each cycle
// with the interlock's UV power output and clock::Now. The Viqua reports nothing about its
// lamp, so every figure here is AquaLink's own count of time with the AC relay on.
//
// - **Hours** accrue on monotonic time while the relay is on, never on wall time, so an
//   NTP step can't change them (PRD §7.4).
// - **Starts** count relay off-to-on transitions. Each power cycle shortens lamp life.
// - **Days** (`lamp_d`) run from an epoch on the wall clock: the last `lamp_replaced`, or
//   first boot if there has never been one (the count from cutover, DP-02). A monotonic
//   age is kept beside it. While the wall clock is known the age follows it; while it's
//   unknown the age keeps counting on monotonic time and `lamp_d` comes from the age.
// - **Replaced with the wall clock unknown.** The epoch can't be stamped yet, so the
//   record holds the monotonic age only and `lamp_replaced_ts` is null. The first time the
//   wall clock is known the epoch is back-dated by that age, and `lamp_replaced_ts`
//   becomes that time. A reset before then loses at most kCommitIntervalS of age, plus the
//   time the unit was off.
// - **`lamp_age`**: an info alert raised as warning at `lamp_warn_d` and as alarm at
//   `lamp_alarm_d`. It's raised on a change of status, so it notifies once per level, and
//   resolved when the status returns to ok (a `lamp_replaced`, or a larger threshold).
// - **Persistence**: one NVS record, "lamp". Hours, starts and age commit at most every
//   kCommitIntervalS (flash wear), and at once on a start, `lamp_replaced` or an entered date.
//   A start can't wait: after a reset that holds the relay (FR-A8) nothing would count it again.
//   flush() commits before an OTA reboot. An unplanned reset loses at most
//   kCommitIntervalS of hours and age.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "storage/nvs_store.h"

namespace aqualink::lamp {

using clock::Now;

enum class Status : uint8_t { Ok, Warning, Alarm };
const char* wire(Status s);  // "ok" | "warning" | "alarm"

enum class LoadResult : uint8_t {
  FirstBoot,  // no record: counting from now
  Loaded,
  Corrupt,    // unreadable: counting from now, logged
};
const char* wire(LoadResult r);

// Contract §3.2 lamp fields.
struct View {
  uint32_t hours_s;           // seconds with the relay on since the epoch
  uint32_t lamp_h_tenths;     // `lamp_h` × 10, rounded down
  uint32_t lamp_d;            // `lamp_d`
  int64_t  replaced_unix_s;   // `lamp_replaced_ts`; 0 for null
  Status   status;            // `lamp_status`
  uint32_t starts;            // `lamp_starts` (contract revision 6)
  bool     replaced;          // false: counting from first boot, never replaced
};

class Lamp {
 public:
  static constexpr const char* kKey              = "lamp";
  static constexpr uint32_t    kCommitIntervalS  = 3600;

  Lamp(const config::Config& cfg, storage::Backend& backend, alerts::AlertSink& alerts);

  // Boot. Reads "lamp"; with no record (or an unreadable one) starts counting from now
  // and writes the record at once. Raises `lamp_age` if the lamp is already past a limit.
  // `held`: the relay stayed on through a warm reset (FR-A8), so this isn't a start, and hours
  // count from the boot.
  LoadResult begin(Now now, bool held = false);

  // One evaluation. `uv_power` is the interlock's AC relay output for this cycle.
  void tick(bool uv_power, Now now);

  // `cmd/service` `lamp_replaced` and the panel: zero hours and starts, set the epoch to
  // now (or to be back-dated once the wall clock is known), resolve `lamp_age`, persist at
  // once. Returns the write's result; the reset holds in RAM either way.
  bool replaced(Now now);

  // FR-C9, before installation: forgets hours, starts and the date, and counts from now as a
  // first boot does. Persists at once; returns the write's result.
  bool forget(Now now);

  // Console, for the lamp already installed at cutover (DP-02): the date it was replaced
  // and the hours it has run, if known. False, and nothing changes, if `replaced_unix_s`
  // is before clock::kMinPlausibleUnix or after now (when the wall clock is known).
  bool enterReplaced(int64_t replaced_unix_s, uint32_t hours_s, Now now);

  // Commits now if anything changed. True if nothing was pending or the write succeeded.
  bool flush(Now now);

  View     view(Now now) const;
  Status   status() const { return status_; }
  bool     dirty() const { return dirty_; }
  uint32_t commits() const { return commits_; }
  uint32_t writeFailures() const { return write_failures_; }

 private:
  void     accrue(bool uv_power, Now now);
  void     syncWall(Now now);
  uint32_t days(Now now) const;
  void     evaluate(Now now);
  bool     commit(Now now);

  const config::Config& cfg_;
  storage::Backend&     be_;
  alerts::AlertSink&    alerts_;

  // Persisted.
  uint32_t hours_s_    = 0;
  uint32_t starts_     = 0;
  int64_t  epoch_unix_ = 0;  // 0 = not yet stamped
  uint32_t age_s_      = 0;  // monotonic age since the epoch
  bool     replaced_   = false;

  // RAM.
  bool     started_        = false;
  bool     last_power_     = false;
  uint32_t last_mono_s_    = 0;
  bool     dirty_          = false;
  bool     start_unsaved_  = false;
  uint32_t last_commit_s_  = 0;
  Status   status_         = Status::Ok;
  uint32_t commits_        = 0;
  uint32_t write_failures_ = 0;
};

}  // namespace aqualink::lamp

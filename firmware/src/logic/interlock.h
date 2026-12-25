// SPDX-License-Identifier: MIT
//
// UV and valve interlock state machine (PRD §5.4, §5.5; contract §3.2, §3.3, §4.0–§4.2).
// Task FW-03. SAFETY-CRITICAL.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). Driven by debounced inputs, commands and
// time; it reads no clock and touches no pin. The `logic` task calls tick() at 2 Hz and
// hands outputs() to the `io` task.
//
// What it guarantees, and the tests check:
// - Boot starts with both relays off, unless logic/warm_reset decided that one holds through
//   a warm reset (FR-A8). A stored latch keeps the valve closed either way (FR-V4, FR-UV7).
// - The valve relay is on only while UV is on and ready, no latch is set, the branch is
//   live, no mains-loss shutdown holds, the dwell has passed and an open is wanted.
//   The dwell is the minimum closed time: it runs from any close and from boot, and delays
//   only opening (FR-V6).
// - Protective closes are immediate: a latch, UV not ready (except below), branch loss, mains
//   loss, panel shutdown. Planned ones (a `closed` command, a UV-off command, and a restart, which asks
//   openHoldLeft()) wait until the valve has been powered for `valve_min_open_s`, so its
//   closing capacitor is charged (FR-V10). The span is timed from DI 1. Power lost sooner, for
//   any reason, raises `valve_close_unconfirmed`.
// - **The interlock test (FR-UV9, D38) is the one exception, and it's bounded.** A commanded
//   UV-off with the valve powered open, UV ready and nothing latched turns UV off and keeps
//   Relay 1 on, to see the Viqua contact cut the valve's 12 V. The first tick that sees it, or
//   sees anything protective, opens the relay, and so does the last tick inside the limit, which
//   is 10 s at most. Nothing here assumes the manual ball valve is closed. HoldGuard repeats
//   the limit in the `io` task, for a logic task that has stopped, and a timer in app/warm_boot
//   restarts the unit, which opens the relay, if the `io` task has stopped too.
// - The panel lock (FR-A10) refuses every on and open from HA and the console, and never an off or
//   a close. Only panelLock() sets or removes it. It moves no relay and doesn't stop what's already
//   asked for: in `auto` the system may still come back by itself.
// - An off or a close outlasts any reset. A panel one is in flash before a warm reset's record has
//   it, and a write to flash can fail, so where the two differ, begin() takes the one that's off or
//   closed. The record says so with a flag of its own, not with the mode's default, and never for an
//   off that's only there because nothing could be read at boot (uv_kept_off_).
// - Five safety latches (contract §5.4): uv_fault (FR-UV6, FR-UV3 timeout), uv_sense_fault
//   (FR-UV8), valve_circuit_fault (FR-V7, R-LEGACY-3), valve_branch_fault (FR-V8) and
//   interlock_fault (FR-UV9). Each is
//   persisted before it's reported, and only panelClear() clears them (FR-A6, FR-UI3).
//   No command method can.
// - Branch loss suppresses FR-V7, FR-UV8 and FR-UV6, since DI 1 and DI 2 are dead then.
// - `manual` control mode never powers UV or opens the valve without a request, and any
//   close cancels the request (contract §4.0, FR-V9).
//
// The hardware series contact (R-LEGACY-1) protects the house whatever this code does.

#pragma once

#include <cstdint>

#include "clock/clock.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "storage/nvs_store.h"

namespace aqualink::interlock {

using clock::Now;
using config::ControlMode;

// Debounced inputs from the `io` task (FR-DI3).
struct Inputs {
  bool v12;       // DI 1: 12 V at the valve
  bool not_ready; // DI 2: Viqua NC closed. True whenever the Viqua isn't ready
  bool branch;    // DI 5: valve branch live after the fuse
  bool mains_loss; // FR-PW4 mains-loss shutdown in force (FW-15); only with `mains` at `on`
};

struct Outputs {
  bool uv_power;     // AC module relay (FR-UV1)
  bool valve_relay;  // Relay 1, NO (FR-V1)
};

enum class UvMode : uint8_t { Off, On, Auto };                 // contract §3.2 `mode`
enum class UvState : uint8_t { Off, Warming, Ready, Fault };   // contract §3.2 `state`
enum class UvOffReason : uint8_t { None, Boot, Command, MainsLoss, PanelShutdown };
enum class ValveMode : uint8_t { Closed, OpenRequest, Auto };  // contract §3.3 `mode`
enum class ValveState : uint8_t { Closed, Open, Fault };
// Contract §3.3 `closed_reason`, in its list order: the first that holds is reported.
enum class ClosedReason : uint8_t {
  None, Boot, Command, NoRequest, UvNotReady, UvFault, ValveFault, InterlockFault, BranchLost,
  MainsLoss
};
// Contract §3.13 `phase`.
enum class Phase : uint8_t {
  Off, OffWait, Testing, UvWait, UvWarming, ValveWait, ValveClosed, On, MainsLoss, Fault
};
// FR-UV9. Stored: append, never reorder.
enum class TestResult : uint8_t { None, Passed, Failed, Inconclusive };
enum class Pending : uint8_t { None, On, Off };

const char* wire(UvMode m);
const char* wire(UvState s);
const char* wire(UvOffReason r);  // "" for None (publish null)
const char* wire(ValveMode m);
const char* wire(ValveState s);
const char* wire(ClosedReason r);  // "" for None (publish null)
const char* wire(Phase p);
const char* wire(TestResult r);    // "" for None (publish null)

enum class UvCmd : uint8_t { On, Off, Auto };
enum class ValveCmd : uint8_t { OpenRequest, Auto, Closed };
enum class SystemCmd : uint8_t { On, Off };  // FR-A10, contract §4.2b
// Who asks. Remote is HA and the console: the panel lock is for it (FR-A10).
enum class Source : uint8_t { Remote, Panel };

// The logic task's period. The interlock test ends on the last tick inside its limit.
inline constexpr uint32_t kTickMs    = 500;
inline constexpr uint32_t kTestMaxMs = 10000;  // FR-UV9, D38: the approved maximum

// The latest FR-UV9 test.
struct TestRecord {
  TestResult result = TestResult::None;
  int64_t    unix_s = 0;  // 0: wall clock unknown
  uint32_t   drop_ms = 0;  // UV off to 12 V gone, as the ticks saw it. Only when Passed
};

// Contract §3.9. Ignored: valid and already in force.
enum class Result : uint8_t { Accepted, Deferred, Rejected, Ignored };
const char* wire(Result r);  // "accepted" | "deferred" | "rejected" | "ignored"

struct CmdResult {
  Result      result;
  const char* reason;  // "" when accepted; "control_mode", "interlock: uv_fault", ...
};

// Modes that persist across reboot (contract §3.2, §3.3). The integrator stores them when
// modesRevision() moves and hands them back at boot.
struct PersistedModes {
  UvMode    uv     = UvMode::Off;
  ValveMode valve  = ValveMode::Closed;
  bool      locked = false;  // FR-A10
  // `manual`: an open request is in force. A cold boot ends it, so `valve` says Closed.
  bool      requested = false;
  bool      missing    = false;  // no record was found, so this says nothing
  bool      unreadable = false;  // there is one, but it can't be read: off, closed, unlocked
};

// What a warm reset carries over (FR-A8): saved each tick in RTC memory by logic/warm_reset.
// Times are ages in seconds at the save, because the monotonic clock restarts at boot.
struct Carry {
  bool      uv_power       = false;
  bool      valve_relay    = false;
  UvMode    uv_mode        = UvMode::Off;
  ValveMode valve_mode     = ValveMode::Closed;
  bool      request_active = false;
  bool      closed_by_cmd  = false;
  bool      seen_ready     = false;  // FR-UV6: ready since this power-on
  bool      not_ready      = true;   // DI 2
  bool      branch_live    = false;
  bool      powered        = false;  // DI 1 on an open valve
  bool      power_seen     = false;
  bool      close_unsure   = false;
  uint32_t  uv_on_s        = 0;
  uint32_t  branch_live_s  = 0;
  uint32_t  powered_s      = 0;
  uint32_t  opened_s       = 0;
  uint16_t  open_hold_s    = 0;  // openHoldLeft(): above 0, a close now is early (FR-V10)
  bool      locked         = false;  // FR-A10. Flash has it too
  bool      testing        = false;  // FR-UV9: the reset ended a test
  // FR-A10: UV mode off, and valve mode closed, whatever flash says. False: flash decides.
  bool      uv_kept_off     = false;
  bool      valve_kept_shut = false;
};

// How to start. The default is a cold boot: both relays off, nothing carried.
struct Start {
  bool    hold_uv    = false;  // the AC relay is on and stays on
  bool    hold_valve = false;  // Relay 1 is on and stays on. Only with hold_uv
  bool    resume     = false;  // an open request stays in force. Only with hold_uv
  bool    crash_loop = false;  // both modes go off until a command or a panel enable
  uint8_t latches    = 0;      // safety latches in force before the reset, if its record survived
  Carry   carry;
};

struct UvView {
  UvMode      mode;
  UvState     state;
  bool        power;
  int8_t      ready;               // 1, 0, or -1 for null (branch lost)
  int32_t     warmup_remaining_s;  // -1 for null
  Pending     pending;
  int32_t     pending_s;           // -1 for null
  UvOffReason off_reason;
  bool        fault_latched;
  bool        sense_fault_latched;
};

struct ValveView {
  ValveMode    mode;
  ValveState   state;
  bool         relay;
  int8_t       v12;  // 1, 0, or -1 for null (branch lost)
  bool         branch;
  ClosedReason closed_reason;
  int32_t      dwell_s;  // until the next open is allowed (FR-V6); -1 for null
  bool         pending_close;  // a planned close waits for FR-V10
  int32_t      pending_s;      // until it happens; -1 for null
  bool         circuit_fault_latched;
  bool         branch_fault_latched;
};

// Contract §3.13.
struct SystemView {
  bool       on;       // the UV mode isn't off
  Phase      phase;
  int32_t    phase_s;  // -1 for null
  bool       locked;   // FR-A10
  bool       planned;  // the latest UV or valve change was commanded
  TestRecord test;
  bool       interlock_latched;  // interlock_fault
};

// The `io` task's own limit on FR-UV9. Relay 1 on with UV off is only ever a test, so past
// kTestMaxMs of it the relay goes off, whatever logic last asked for.
class HoldGuard {
 public:
  static constexpr uint32_t kPassMs = 40;  // the io period: act on the last pass inside the limit
  // What to drive. Call on every pass.
  Outputs limit(Outputs want, uint32_t ms);
  bool    tripped() const { return tripped_; }

 private:
  bool     timing_  = false;
  bool     tripped_ = false;
  uint32_t since_   = 0;
};

class Interlock {
 public:
  Interlock(const config::Config& cfg, storage::LatchStore& latches, alerts::AlertSink& alerts);

  // Boot. Both relays off. Loads the persisted latches and re-lists their alerts, and
  // applies the persisted modes per control mode: in `manual`, UV off and valve closed
  // whatever was stored (contract §4.0).
  // With `s.hold_uv` the saved UV state and timers carry on instead, and the valve's as
  // `hold_valve` and `resume` say (FR-A8). A latch from either store drops both of those.
  void begin(const PersistedModes& stored, Now now, const Start& s = Start{});

  // FR-A8: validation didn't finish in time. Both relays off, as after a cold boot.
  void dropHeld(Now now);

  Carry   carry(Now now) const;
  uint8_t latchMask() const;
  // Something wants the valve open, whether or not the interlock allows it.
  bool    openWanted() const { return wantValveOpen(); }

  // The stored result, before begin(): a reset during a test then replaces it.
  void restoreTest(const TestRecord& t) { test_ = t; }

  // One evaluation. Call at the logic rate with fresh debounced inputs.
  void tick(const Inputs& in, Now now);

  Outputs outputs() const { return Outputs{uv_power_, valve_relay_}; }

  // --- commands (contract §4.1, §4.2, §4.2b). None can clear a latch. Source::Panel is for the
  // ui task only, after its confirm guard: the panel lock doesn't apply to it. ---
  CmdResult uvCommand(UvCmd cmd, Now now, Source src = Source::Remote);
  CmdResult valveCommand(ValveCmd cmd, Now now, Source src = Source::Remote);
  CmdResult systemCommand(SystemCmd cmd, Now now, Source src = Source::Remote);

  // --- panel (FR-UI3, FR-UI4). The ui task calls these after its confirm guard. ---
  // The panel lock (FR-A10). Moves nothing.
  CmdResult panelLock(bool on);
  // Everything off now, with no wait and no test.
  void panelShutdown(Now now);
  // The system on.
  void panelEnable(Now now);
  // Clears every safety latch: persists the clear, then clears the alerts. A condition
  // still present latches again on the next tick, as a new record.
  void panelClear(Now now);

  // --- state ---
  bool anyLatch() const;
  bool latched(alerts::AlertId id) const;
  bool locked() const { return locked_; }
  bool systemOn() const { return uv_mode_ != UvMode::Off; }
  bool testing() const { return testing_; }
  const TestRecord& lastTest() const { return test_; }
  uint32_t testRevision() const { return test_rev_; }  // moves with each new result
  void     forgetTest();                               // FR-C9
  // FR-V10: seconds a planned close must still wait. 0 with the valve closed, or powered for
  // long enough. Protective closes never ask.
  uint32_t openHoldLeft(Now now) const;
  // Seconds a planned restart must wait: openHoldLeft(), or the rest of a test.
  uint32_t restartHoldLeft(Now now) const;

  UvView     uvView(Now now) const;
  ValveView  valveView(Now now) const;
  SystemView systemView(Now now) const;

  PersistedModes persistedModes() const;
  uint32_t       modesRevision() const { return modes_rev_; }

 private:
  // Latch slots, in storage::kLatchAlerts order.
  enum Latch : uint8_t { kUvFault, kUvSense, kCircuit, kBranch, kInterlock, kLatchCount };
  static_assert(kLatchCount == storage::kLatchCount, "one slot per stored latch");

  bool manual() const { return cfg_.controlMode() == ControlMode::Manual; }
  void latch(Latch l, const char* reason, Now now);
  void applyControlMode();
  void setUvMode(UvMode m);
  void setValveMode(ValveMode m, bool by_command);
  void cancelRequest();
  void keepOff();  // someone wants what's off now to stay off
  bool uvReady(Now now) const;  // power on, branch stable, Viqua ready
  // UV is wanted on and is either waiting out its minimum off-time or still inside the
  // warm-up window: an open request waits for it rather than being cancelled.
  bool uvOnTheWay(Now now) const;
  bool branchStable(Now now) const;
  // Branch dead now (after the first tick) or latched. A branch that's live but still
  // settling isn't "lost": uvReady() is false through the settle time instead.
  bool branchLost() const { return latched_[kBranch] || (have_inputs_ && !in_.branch); }
  bool wantUvPower() const;
  bool wantValveOpen() const;
  // First reason the valve can't open now, ignoring boot/command/no_request and the dwell.
  // skip_on_the_way: don't count UV that's coming (uvOnTheWay) as a blocker.
  ClosedReason interlockBlocker(Now now, bool skip_on_the_way) const;
  // The same for opening, or asking to: a UV-off in force blocks that too. It
  // doesn't close a valve that's open, because the planned UV-off will.
  ClosedReason openBlocker(Now now, bool skip_on_the_way) const;
  ClosedReason latchReason() const;  // None without a latch
  // `planned`: it belongs to a commanded UV-off.
  void         closeValve(Now now, bool planned = false);
  bool         lockedOut(Source src) const { return locked_ && src != Source::Panel; }
  void         powerUvOff(UvOffReason why, Now now);
  UvOffReason  commandedOff() const;
  uint32_t     uvOffWait(Now now) const;  // FR-UV4 and FR-V10
  const char*  uvOffWaitReason(Now now) const;
  // FR-UV9.
  bool         canTest(Now now) const;
  uint32_t     testLimitMs() const;
  uint32_t     testLeftS(Now now) const;
  void         stepTest(Now now);
  void         endTest(TestResult r, uint32_t drop_ms, Now now);  // opens Relay 1
  // FR-V10: follows DI 1 through the valve's powered span.
  void         trackPower(Now now);
  void         endSpan(Now now);
  void         warnEarlyClose(uint32_t powered_s, Now now);
  bool         dwellOver(Now now) const;
  uint32_t     dwellLeft(Now now) const;
  void         stepUv(Now now);
  void         stepValve(Now now);
  void         checkFaults(Now now);

  const config::Config& cfg_;
  storage::LatchStore&  store_;
  alerts::AlertSink&    alerts_;

  Inputs   in_{};
  bool     have_inputs_ = false;
  bool     branch_was_live_ = false;
  uint32_t branch_live_since_ = 0;

  // Latches
  bool     latched_[kLatchCount] = {};
  uint32_t circuit_since_  = 0;
  bool     circuit_timing_ = false;
  uint32_t branch_since_   = 0;
  bool     branch_timing_  = false;

  // UV
  UvMode      uv_mode_    = UvMode::Off;
  bool        uv_power_   = false;
  uint32_t    uv_on_since_  = 0;
  uint32_t    uv_off_since_ = 0;
  bool        seen_ready_ = false;
  UvOffReason off_reason_ = UvOffReason::Boot;

  // Valve
  ValveMode   valve_mode_      = ValveMode::Closed;
  bool        valve_relay_     = false;
  bool        request_active_  = false;
  bool        closed_by_cmd_   = false;
  // The mode is off or closed because something made it so: a command, `manual`, a crash loop, a
  // saved record. False while that's only the default after a boot that found nothing readable.
  bool        uv_kept_off_     = false;
  bool        valve_kept_shut_ = false;
  bool        boot_hold_       = true;
  uint32_t    closed_at_       = 0;      // the last close, or boot (FR-V6)
  uint32_t    opened_at_       = 0;      // Relay 1's last close of its contact
  bool        powered_         = false;  // DI 1 shows 12 V on an open valve
  bool        power_seen_      = false;  // ... at some time in this opening
  uint32_t    powered_since_   = 0;
  bool        close_unsure_    = false;  // `valve_close_unconfirmed` is active

  bool locked_       = false;  // the panel lock (FR-A10)
  bool off_by_panel_ = false;  // the latest off command came from the panel
  bool mains_loss_   = false;

  // FR-UV9. While testing_, UV is off and Relay 1 is on.
  bool       testing_       = false;
  Now        test_since_{0, 0};
  bool       keep_request_  = false;  // an open request made during the test outlives its close
  TestRecord test_;
  uint32_t   test_rev_      = 0;

  // Contract §3.13 `planned`: the relays' latest change, and whether a command is behind the next.
  bool commanded_ = false;
  bool planned_   = false;

  ControlMode last_control_ = ControlMode::Manual;
  uint32_t    modes_rev_    = 0;
};

}  // namespace aqualink::interlock

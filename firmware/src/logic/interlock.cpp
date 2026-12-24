// SPDX-License-Identifier: MIT
//
// UV and valve interlock (PRD §5.4, §5.5; contract §4.0–§4.2). Task FW-03. Arduino-free.
// SAFETY-CRITICAL: read interlock.h's guarantees before changing anything here.

#include "logic/interlock.h"

#include <algorithm>
#include <cstdio>

#include "log/log.h"

namespace aqualink::interlock {

using alerts::AlertId;
using config::Key;

namespace {

constexpr const char* kTag = "ilk";

constexpr CmdResult kLockedOut{Result::Rejected, "panel_locked"};

// Latch slot → alert ID. Order matches Interlock::Latch.
constexpr const AlertId (&kLatchAlert)[storage::kLatchCount] = storage::kLatchAlerts;

const char* interlock_reason(ClosedReason r) {
  switch (r) {
    case ClosedReason::UvNotReady: return "interlock: uv_not_ready";
    case ClosedReason::UvFault: return "interlock: uv_fault";
    case ClosedReason::ValveFault: return "interlock: valve_fault";
    case ClosedReason::InterlockFault: return "interlock: interlock_fault";
    case ClosedReason::BranchLost: return "interlock: branch_lost";
    case ClosedReason::MainsLoss: return "interlock: mains_loss";
    default: return "interlock";
  }
}

uint32_t since(Now now, uint32_t t) { return now.mono_s - t; }

}  // namespace

// --- wire names ---------------------------------------------------------------------------

const char* wire(UvMode m) {
  switch (m) {
    case UvMode::On: return "on";
    case UvMode::Auto: return "auto";
    default: return "off";
  }
}
const char* wire(UvState s) {
  switch (s) {
    case UvState::Warming: return "warming";
    case UvState::Ready: return "ready";
    case UvState::Fault: return "fault";
    default: return "off";
  }
}
const char* wire(UvOffReason r) {
  switch (r) {
    case UvOffReason::Boot: return "boot";
    case UvOffReason::Command: return "command";
    case UvOffReason::MainsLoss: return "mains_loss";
    case UvOffReason::PanelShutdown: return "panel_shutdown";
    default: return "";
  }
}
const char* wire(ValveMode m) {
  switch (m) {
    case ValveMode::OpenRequest: return "open_request";
    case ValveMode::Auto: return "auto";
    default: return "closed";
  }
}
const char* wire(ValveState s) {
  switch (s) {
    case ValveState::Open: return "open";
    case ValveState::Fault: return "fault";
    default: return "closed";
  }
}
const char* wire(ClosedReason r) {
  switch (r) {
    case ClosedReason::Boot: return "boot";
    case ClosedReason::Command: return "command";
    case ClosedReason::NoRequest: return "no_request";
    case ClosedReason::UvNotReady: return "uv_not_ready";
    case ClosedReason::UvFault: return "uv_fault";
    case ClosedReason::ValveFault: return "valve_fault";
    case ClosedReason::InterlockFault: return "interlock_fault";
    case ClosedReason::BranchLost: return "branch_lost";
    case ClosedReason::MainsLoss: return "mains_loss";
    default: return "";
  }
}
const char* wire(Phase p) {
  switch (p) {
    case Phase::OffWait: return "off_wait";
    case Phase::Testing: return "testing";
    case Phase::UvWait: return "uv_wait";
    case Phase::UvWarming: return "uv_warming";
    case Phase::ValveWait: return "valve_wait";
    case Phase::ValveClosed: return "valve_closed";
    case Phase::On: return "on";
    case Phase::MainsLoss: return "mains_loss";
    case Phase::Fault: return "fault";
    default: return "off";
  }
}
const char* wire(TestResult r) {
  switch (r) {
    case TestResult::Passed: return "passed";
    case TestResult::Failed: return "failed";
    case TestResult::Inconclusive: return "inconclusive";
    default: return "";
  }
}
const char* wire(Result r) {
  switch (r) {
    case Result::Deferred: return "deferred";
    case Result::Rejected: return "rejected";
    case Result::Ignored: return "ignored";
    default: return "accepted";
  }
}

// --- the io task's limit ------------------------------------------------------------------

Outputs HoldGuard::limit(Outputs want, uint32_t ms) {
  if (!want.valve_relay || want.uv_power) {
    timing_  = false;
    tripped_ = false;
    return want;
  }
  if (!timing_) {
    timing_ = true;
    since_  = ms;
  }
  if (ms - since_ + kPassMs >= kTestMaxMs) tripped_ = true;
  if (tripped_) want.valve_relay = false;
  return want;
}

// --- setup --------------------------------------------------------------------------------

Interlock::Interlock(const config::Config& cfg, storage::LatchStore& latches,
                     alerts::AlertSink& alerts)
    : cfg_(cfg), store_(latches), alerts_(alerts) {}

void Interlock::begin(const PersistedModes& stored, Now now, const Start& s) {
  // FR-V4: closed and unpowered, whatever was stored. FR-A8's exceptions come last.
  in_              = Inputs{};
  uv_power_        = false;
  valve_relay_     = false;
  seen_ready_      = false;
  uv_off_since_    = now.mono_s;
  off_reason_      = UvOffReason::Boot;
  closed_at_       = now.mono_s;
  powered_         = false;
  power_seen_      = false;
  close_unsure_    = false;
  boot_hold_       = true;
  request_active_  = false;
  // Whichever says locked: a failed write to flash can't lose the lock through a warm reset.
  locked_          = stored.locked || s.carry.locked;
  off_by_panel_    = false;
  testing_         = false;
  keep_request_    = false;
  commanded_       = false;
  planned_         = false;
  mains_loss_      = false;
  branch_was_live_ = false;
  have_inputs_     = false;
  circuit_timing_  = false;
  branch_timing_   = false;
  last_control_    = cfg_.controlMode();

  // FR-UV7: re-list every persisted latch. An unreadable record sets them all.
  storage::LatchLoad ll = store_.load();
  for (int l = 0; l < kLatchCount; ++l) {
    // In force before the reset but not in flash: the write failed, or never happened. The
    // reverse, a clear that flash missed, stays latched.
    if ((s.latches & (1u << l)) && !store_.isSet(kLatchAlert[l])) store_.set(kLatchAlert[l], 0);
    latched_[l] = store_.isSet(kLatchAlert[l]);
    if (latched_[l]) alerts_.restoreSafety(kLatchAlert[l], store_.raisedUnix(kLatchAlert[l]), now);
  }

  // Contract §4.0: in manual, UV off and valve closed until each gets a command.
  UvMode    uv    = manual() ? UvMode::Off : stored.uv;
  ValveMode valve = manual() || stored.valve == ValveMode::OpenRequest ? ValveMode::Closed
                                                                      : stored.valve;
  const Carry& c = s.carry;
  // An off or a close that flash missed (FR-A10), whether UV holds or not.
  if (c.uv_kept_off) uv = UvMode::Off;
  if (c.valve_kept_shut) valve = ValveMode::Closed;
  const bool   hold_valve = s.hold_uv && s.hold_valve && !anyLatch();
  const bool   resume     = s.hold_uv && s.resume && !anyLatch();
  if (s.crash_loop) {
    uv    = UvMode::Off;
    valve = ValveMode::Closed;
  } else if (s.hold_uv) {
    // Ages count from the save, before this boot's clock started at 0; the subtraction wraps,
    // and so does since().
    uv_power_          = true;
    uv_on_since_       = 0u - c.uv_on_s;
    seen_ready_        = c.seen_ready;
    off_reason_        = UvOffReason::None;
    branch_was_live_   = c.branch_live;
    branch_live_since_ = 0u - c.branch_live_s;
    // The last inputs seen, until the first tick brings fresh ones.
    in_.branch    = c.branch_live;
    in_.not_ready = c.not_ready;
    in_.v12       = c.powered;
    uv            = c.uv_mode;
    if (manual() && uv == UvMode::Auto) uv = UvMode::On;  // as applyControlMode()
    valve = c.valve_mode;
    // An off or a close that the record missed (FR-A10).
    if (!stored.missing) {
      if (stored.uv == UvMode::Off) uv = UvMode::Off;
      if (stored.valve == ValveMode::Closed && !stored.requested) valve = ValveMode::Closed;
    }
    if (manual() && valve == ValveMode::Auto) valve = ValveMode::OpenRequest;
    // With a UV-off waiting, a valve that the reset closed stays closed (FR-A10).
    const bool open = hold_valve || (resume && uv != UvMode::Off);
    if (valve == ValveMode::OpenRequest && !open) valve = ValveMode::Closed;
    request_active_ = valve == ValveMode::OpenRequest;
    boot_hold_      = !(resume || hold_valve);
    if (hold_valve) {
      valve_relay_   = true;
      opened_at_     = 0u - c.opened_s;
      powered_       = c.powered;
      power_seen_    = c.power_seen;
      powered_since_ = 0u - c.powered_s;
    }
  }
  if (uv != stored.uv || valve != stored.valve || locked_ != stored.locked) ++modes_rev_;
  uv_mode_       = uv;
  valve_mode_    = valve;
  const bool known = s.crash_loop || !(stored.missing || stored.unreadable);
  uv_kept_off_     = uv == UvMode::Off && (known || c.uv_kept_off);
  valve_kept_shut_ = valve == ValveMode::Closed && (known || c.valve_kept_shut);
  closed_by_cmd_ = valve == ValveMode::Closed && !s.crash_loop &&
                   (s.hold_uv ? c.closed_by_cmd || uv == UvMode::Off : !manual());

  // FR-V10: the reset itself may have cut the valve's power too soon, or an earlier warning may
  // still stand. Info alerts don't survive a reboot, so raise it again.
  if (c.valve_relay && !hold_valve && c.open_hold_s > 0) {
    warnEarlyClose(c.powered ? c.powered_s : c.opened_s, now);
  } else if (c.close_unsure) {
    close_unsure_ = true;
    alerts_.raise(AlertId::ValveCloseUnconfirmed, alerts::Severity::Warning,
                  "May be part open since an earlier power loss. Check it", now);
  }

  // FR-UV9: any reset ends a test. Relay 1 is off by now (logic/warm_reset).
  if (c.testing) {
    test_ = TestRecord{TestResult::Inconclusive, now.unix_s, 0};
    ++test_rev_;
  }

  LOG_I(kTag, "boot control=%s uv_mode=%s valve_mode=%s latch=%s uv=%d sense=%d circuit=%d "
              "branch=%d interlock=%d locked=%d",
        config::wire(cfg_.controlMode()), wire(uv_mode_), wire(valve_mode_),
        ll == storage::LatchLoad::Corrupt ? "corrupt" : "ok", latched_[kUvFault],
        latched_[kUvSense], latched_[kCircuit], latched_[kBranch], latched_[kInterlock],
        locked_);
  if (s.hold_uv || s.crash_loop) {
    LOG_W(kTag, "warm reset uv_held=%d valve_held=%d resume=%d crash_loop=%d", uv_power_,
          valve_relay_, resume, s.crash_loop);
  }
}

void Interlock::dropHeld(Now now) {
  if (testing_) endTest(TestResult::Inconclusive, 0, now);
  closeValve(now);
  cancelRequest();
  if (uv_power_) powerUvOff(UvOffReason::Boot, now);
  boot_hold_ = true;
  if (manual()) setUvMode(UvMode::Off);
  LOG_E(kTag, "held relays dropped");
}

Carry Interlock::carry(Now now) const {
  Carry c;
  c.uv_power       = uv_power_;
  c.valve_relay    = valve_relay_;
  c.uv_mode        = uv_mode_;
  c.valve_mode     = valve_mode_;
  c.request_active = request_active_;
  c.closed_by_cmd  = closed_by_cmd_;
  c.seen_ready     = seen_ready_;
  c.not_ready      = in_.not_ready;
  c.branch_live    = branch_was_live_;
  c.powered        = powered_;
  c.power_seen     = power_seen_;
  c.close_unsure   = close_unsure_;
  c.uv_on_s        = uv_power_ ? since(now, uv_on_since_) : 0;
  c.branch_live_s  = branch_was_live_ ? since(now, branch_live_since_) : 0;
  c.powered_s      = powered_ ? since(now, powered_since_) : 0;
  c.opened_s       = valve_relay_ ? since(now, opened_at_) : 0;
  c.open_hold_s    = static_cast<uint16_t>(openHoldLeft(now));  // at most 600
  c.locked         = locked_;
  c.testing        = testing_;
  c.uv_kept_off     = uv_kept_off_;
  c.valve_kept_shut = valve_kept_shut_;
  return c;
}

uint8_t Interlock::latchMask() const {
  uint8_t m = 0;
  for (int l = 0; l < kLatchCount; ++l) m = static_cast<uint8_t>(m | (latched_[l] ? 1u << l : 0u));
  return m;
}

// --- helpers ------------------------------------------------------------------------------

bool Interlock::anyLatch() const {
  for (bool l : latched_) {
    if (l) return true;
  }
  return false;
}

bool Interlock::latched(AlertId id) const {
  for (int l = 0; l < kLatchCount; ++l) {
    if (kLatchAlert[l] == id) return latched_[l];
  }
  return false;
}

void Interlock::latch(Latch l, const char* reason, Now now) {
  if (latched_[l]) return;
  latched_[l] = true;
  commanded_  = false;
  // Persist before reporting, so the alert never outlives a latch the flash didn't keep
  // without a log line saying so (FR-UV7). The latch holds in RAM either way.
  store_.set(kLatchAlert[l], now.unix_s);
  alerts_.raise(kLatchAlert[l], alerts::Severity::Alarm, reason, now);
  LOG_W(kTag, "latch %s: %s", alerts::info(kLatchAlert[l]).wire_id, reason);
}

bool Interlock::branchStable(Now now) const {
  // DI 1 and DI 2 mean nothing with the branch dead, and their debounce lags DI 5's when it
  // returns, so they're trusted only after the branch has been live for the settle time.
  return in_.branch && branch_was_live_ &&
         since(now, branch_live_since_) >= cfg_.u32(Key::UvSenseSettleS);
}

bool Interlock::uvReady(Now now) const {
  return uv_power_ && branchStable(now) && !in_.not_ready;
}

bool Interlock::wantUvPower() const {
  return uv_mode_ != UvMode::Off && !mains_loss_;
}

bool Interlock::uvOnTheWay(Now now) const {
  if (!wantUvPower()) return false;
  if (!uv_power_) return true;  // waiting out the minimum off-time
  return !seen_ready_ && since(now, uv_on_since_) < cfg_.u32(Key::UvWarmupTimeoutS);
}

bool Interlock::wantValveOpen() const {
  if (boot_hold_) return false;
  if (valve_mode_ == ValveMode::Auto && !manual()) return true;
  return valve_mode_ == ValveMode::OpenRequest && request_active_;
}

ClosedReason Interlock::latchReason() const {
  if (latched_[kUvFault] || latched_[kUvSense]) return ClosedReason::UvFault;
  if (latched_[kCircuit]) return ClosedReason::ValveFault;
  if (latched_[kInterlock]) return ClosedReason::InterlockFault;
  if (latched_[kBranch]) return ClosedReason::BranchLost;
  return ClosedReason::None;
}

ClosedReason Interlock::interlockBlocker(Now now, bool skip_on_the_way) const {
  if (!uvReady(now) && !(skip_on_the_way && uvOnTheWay(now))) return ClosedReason::UvNotReady;
  const ClosedReason l = latchReason();
  if (l != ClosedReason::None) return l;
  if (branchLost()) return ClosedReason::BranchLost;
  if (mains_loss_) return ClosedReason::MainsLoss;
  return ClosedReason::None;
}

ClosedReason Interlock::openBlocker(Now now, bool skip_on_the_way) const {
  const ClosedReason b = interlockBlocker(now, skip_on_the_way);
  if (b != ClosedReason::None) return b;
  if (!wantUvPower()) return ClosedReason::UvNotReady;  // still on, but a UV-off is waiting
  return ClosedReason::None;
}

bool Interlock::dwellOver(Now now) const {
  return since(now, closed_at_) >= cfg_.u32(Key::ValveDwellS);
}

uint32_t Interlock::dwellLeft(Now now) const {
  uint32_t d = cfg_.u32(Key::ValveDwellS), t = since(now, closed_at_);
  return t >= d ? 0 : d - t;
}

uint32_t Interlock::openHoldLeft(Now now) const {
  if (!valve_relay_) return 0;
  const uint32_t min = cfg_.u32(Key::ValveMinOpenS);
  if (!powered_) {
    // Just opened, and DI 1 hasn't settled yet: the span is still to come. If it never does,
    // FR-V7 latches. Once the power has been and gone, waiting charges nothing.
    return power_seen_ ? 0 : min;
  }
  const uint32_t t = since(now, powered_since_);
  return t >= min ? 0 : min - t;
}

uint32_t Interlock::restartHoldLeft(Now now) const {
  return testing_ ? std::max<uint32_t>(testLeftS(now), 1) : openHoldLeft(now);
}

uint32_t Interlock::uvOffWait(Now now) const {
  const uint32_t t = cfg_.u32(Key::UvMinOnS), on = since(now, uv_on_since_);
  return std::max(on >= t ? 0 : t - on, openHoldLeft(now));
}

// Both can hold it: name the longer.
const char* Interlock::uvOffWaitReason(Now now) const {
  return uvOffWait(now) > openHoldLeft(now) || openHoldLeft(now) == 0 ? "uv_min_on_time"
                                                                      : "valve_min_open";
}

void Interlock::warnEarlyClose(uint32_t powered_s, Now now) {
  close_unsure_ = true;
  char r[alerts::kReasonCap];
  std::snprintf(r, sizeof r, "May be part open: %u s of power. Backup: manual gate valve",
                static_cast<unsigned>(powered_s));
  alerts_.raise(AlertId::ValveCloseUnconfirmed, alerts::Severity::Warning, r, now);
  LOG_W(kTag, "valve lost power after %u s, under valve_min_open_s",
        static_cast<unsigned>(powered_s));
}

void Interlock::endSpan(Now now) {
  if (!powered_) return;
  powered_         = false;
  const uint32_t t = since(now, powered_since_);
  if (t < cfg_.u32(Key::ValveMinOpenS)) warnEarlyClose(t, now);
}

void Interlock::trackPower(Now now) {
  if (!valve_relay_) return;  // closeValve() ended the span; DI 1 may lag it
  if (!(in_.branch && in_.v12)) {
    endSpan(now);
    return;
  }
  if (!powered_) {
    powered_       = true;
    power_seen_    = true;
    powered_since_ = now.mono_s;
  }
  if (close_unsure_ && since(now, powered_since_) >= cfg_.u32(Key::ValveMinOpenS)) {
    close_unsure_ = false;
    alerts_.resolve(AlertId::ValveCloseUnconfirmed, now);
  }
}

void Interlock::setUvMode(UvMode m) {
  if (m == uv_mode_) return;
  uv_kept_off_ = m == UvMode::Off;
  uv_mode_ = m;
  ++modes_rev_;
}

void Interlock::setValveMode(ValveMode m, bool by_command) {
  closed_by_cmd_ = m == ValveMode::Closed && by_command;
  if (m == valve_mode_) return;
  valve_kept_shut_ = m == ValveMode::Closed;
  valve_mode_      = m;
  ++modes_rev_;
}

void Interlock::keepOff() {
  uv_kept_off_     = uv_mode_ == UvMode::Off;
  valve_kept_shut_ = valve_mode_ == ValveMode::Closed;
}

void Interlock::cancelRequest() {
  request_active_ = false;
  if (valve_mode_ == ValveMode::OpenRequest) setValveMode(ValveMode::Closed, false);
}

void Interlock::closeValve(Now now, bool planned) {
  if (!valve_relay_) return;
  // Closed before DI 1 could settle: 12 V may have reached the valve for a moment. Past the
  // FR-V7 debounce without DI 1 it never did.
  if (!power_seen_ && since(now, opened_at_) < cfg_.u32(Key::ValveFaultDebounceS)) {
    warnEarlyClose(since(now, opened_at_), now);
  }
  endSpan(now);
  valve_relay_ = false;
  closed_at_   = now.mono_s;
  planned_     = planned;
  if (!planned) commanded_ = false;
  LOG_I(kTag, "valve close");
  // Contract §4.0: any close ends a one-shot request, unless it was made during the test that
  // this close ends (§4.2b).
  if (valve_mode_ == ValveMode::OpenRequest && !keep_request_) {
    request_active_ = false;
    setValveMode(ValveMode::Closed, planned);
  }
}

UvOffReason Interlock::commandedOff() const {
  return off_by_panel_ ? UvOffReason::PanelShutdown : UvOffReason::Command;
}

void Interlock::powerUvOff(UvOffReason why, Now now) {
  uv_power_     = false;
  uv_off_since_ = now.mono_s;
  off_reason_   = why;
  planned_      = why == UvOffReason::Command || why == UvOffReason::PanelShutdown;
  if (!planned_) commanded_ = false;
  LOG_I(kTag, "uv off reason=%s", wire(why));
}

// --- the interlock test (FR-UV9) ----------------------------------------------------------

bool Interlock::canTest(Now now) const {
  return have_inputs_ && valve_relay_ && powered_ && in_.v12 && uvReady(now) && !anyLatch() &&
         !mains_loss_;
}

uint32_t Interlock::testLimitMs() const {
  return std::min(cfg_.u32(Key::InterlockTestS) * 1000, kTestMaxMs);
}

uint32_t Interlock::testLeftS(Now now) const {
  const uint32_t ms = now.mono_ms - test_since_.mono_ms, limit = testLimitMs();
  return ms >= limit ? 0 : (limit - ms + 999) / 1000;
}

void Interlock::stepTest(Now now) {
  if (anyLatch() || mains_loss_ || !in_.branch) {
    endTest(TestResult::Inconclusive, 0, now);
    return;
  }
  const uint32_t ms = now.mono_ms - test_since_.mono_ms, limit = testLimitMs();
  // Late: a stalled tick, when HoldGuard may have cut the 12 V. The seconds are for a caller
  // that gives no milliseconds.
  const bool late = ms >= limit || since(now, test_since_.mono_s) > limit / 1000;
  if (!late && !in_.v12 && in_.not_ready) {
    endTest(TestResult::Passed, ms, now);
    return;
  }
  if (!late && ms + kTickMs < limit) return;
  // The next tick could be past the limit.
  if (!in_.v12) {  // but DI 2 never read not ready
    endTest(TestResult::Inconclusive, 0, now);
    return;
  }
  char r[alerts::kReasonCap];
  std::snprintf(r, sizeof r, "12 V still at the valve %u s after UV off",
                static_cast<unsigned>((ms + 500) / 1000));
  // Relay 1 goes off in this tick either way; the latch keeps it off.
  latch(kInterlock, r, now);
  endTest(TestResult::Failed, 0, now);
}

void Interlock::endTest(TestResult r, uint32_t drop_ms, Now now) {
  testing_ = false;
  test_    = TestRecord{r, now.unix_s, drop_ms};
  ++test_rev_;
  LOG_W(kTag, "interlock test %s drop_ms=%u", wire(r), static_cast<unsigned>(drop_ms));
  closeValve(now, !anyLatch() && !mains_loss_ && in_.branch);
  keep_request_ = false;
}

void Interlock::forgetTest() {
  test_ = TestRecord{};
  ++test_rev_;
}

void Interlock::applyControlMode() {
  ControlMode m = cfg_.controlMode();
  if (m == last_control_) return;
  last_control_ = m;
  // Contract §4.0: a mode change changes nothing physical.
  if (m == ControlMode::Manual) {
    // In a mains-loss shutdown UV is off, and in manual it waits for a command (FR-PW5). That goes for a
    // mode of `on` too, which a change to auto leaves as it is.
    if (mains_loss_) {
      setUvMode(UvMode::Off);
    } else if (uv_mode_ == UvMode::Auto) {
      setUvMode(UvMode::On);
    }
    if (valve_mode_ == ValveMode::Auto) {
      if (valve_relay_) {
        setValveMode(ValveMode::OpenRequest, false);
        request_active_ = true;
      } else {
        setValveMode(ValveMode::Closed, false);
      }
    }
  }
  LOG_I(kTag, "control mode %s", config::wire(m));
}

// --- evaluation ---------------------------------------------------------------------------

void Interlock::tick(const Inputs& in, Now now) {
  in_          = in;
  have_inputs_ = true;
  if (in.branch && !branch_was_live_) branch_live_since_ = now.mono_s;
  branch_was_live_ = in.branch;

  applyControlMode();
  trackPower(now);

  // Mains-loss shutdown (FR-PW4): protective, both modes. In manual it also ends the commands in force.
  if (in.mains_loss && !mains_loss_) {
    mains_loss_ = true;
    commanded_  = false;
    LOG_W(kTag, "mains-loss shutdown");
    if (manual()) {
      setUvMode(UvMode::Off);
      cancelRequest();
    }
  } else if (!in.mains_loss && mains_loss_) {
    mains_loss_ = false;
    LOG_I(kTag, "mains-loss shutdown over");
  }

  checkFaults(now);
  stepUv(now);
  stepValve(now);

  // FR-V4's validation is one full evaluation. In auto the valve may then open by itself;
  // in manual it waits for a command whatever happens (boot reason until then).
  if (!manual()) boot_hold_ = false;
}

void Interlock::checkFaults(Now now) {
  const uint32_t debounce = cfg_.u32(Key::ValveFaultDebounceS);

  // FR-V8: branch dead past the debounce latches.
  if (!in_.branch) {
    if (!branch_timing_) {
      branch_timing_ = true;
      branch_since_  = now.mono_s;
    }
    if (since(now, branch_since_) >= debounce) {
      char r[64];
      std::snprintf(r, sizeof r, "Valve branch dead %u s, check the branch fuse",
                    static_cast<unsigned>(since(now, branch_since_)));
      latch(kBranch, r, now);
    }
  } else {
    branch_timing_ = false;
  }

  // Branch lost or settling: DI 1 and DI 2 say nothing, so FR-V7, FR-UV8 and FR-UV6 wait.
  if (!branchStable(now)) {
    circuit_timing_ = false;
    return;
  }
  const bool ready = !in_.not_ready;

  // FR-UV8: Viqua "ready" with UV off past the settle time.
  if (!uv_power_ && ready && since(now, uv_off_since_) >= cfg_.u32(Key::UvSenseSettleS)) {
    char r[64];
    std::snprintf(r, sizeof r, "DI 2 reads ready with UV off %u s",
                  static_cast<unsigned>(since(now, uv_off_since_)));
    latch(kUvSense, r, now);
  }

  // FR-UV6 and FR-UV3: UV on, warm-up over, Viqua not ready.
  if (uv_power_) {
    if (ready) seen_ready_ = true;
    const uint32_t on       = since(now, uv_on_since_);
    const bool     timedout = on >= cfg_.u32(Key::UvWarmupTimeoutS);
    if (!ready && (seen_ready_ || timedout)) {
      char r[64];
      if (seen_ready_) {
        std::snprintf(r, sizeof r, "Ready lost after warm-up");
      } else {
        std::snprintf(r, sizeof r, "Not ready %u s after power-on", static_cast<unsigned>(on));
      }
      latch(kUvFault, r, now);
    }
  }

  // FR-V7 and R-LEGACY-3: relay on, Viqua ready, no 12 V at the valve past the debounce.
  // Not in the interlock test, where the 12 V is meant to go and FR-UV8 watches DI 2.
  if (valve_relay_ && uv_power_ && ready && !in_.v12) {
    if (!circuit_timing_) {
      circuit_timing_ = true;
      circuit_since_  = now.mono_s;
    }
    if (since(now, circuit_since_) >= debounce) {
      char r[64];
      std::snprintf(r, sizeof r, "Relay 1 on, UV ready, no 12 V at the valve %u s",
                    static_cast<unsigned>(since(now, circuit_since_)));
      latch(kCircuit, r, now);
    }
  } else {
    circuit_timing_ = false;
  }
}

void Interlock::stepUv(Now now) {
  const bool want = wantUvPower();
  // Not before the first inputs: the relay couldn't follow, and the warm-up would run without it.
  if (want && !uv_power_ && !testing_ && have_inputs_) {
    // FR-UV4 minimum off-time applies to every power-on, after a protective off too. It
    // also gives FR-UV8 its settle time at every off interval, boot included, because the
    // §4.6 floor for uv_min_off_s (60) is at least the ceiling for uv_sense_settle_s (60).
    if (since(now, uv_off_since_) >= cfg_.u32(Key::UvMinOffS)) {
      uv_power_    = true;
      uv_on_since_ = now.mono_s;
      seen_ready_  = false;
      off_reason_  = UvOffReason::None;
      planned_     = commanded_;
      LOG_I(kTag, "uv on");
    }
  } else if (!want && uv_power_) {
    // A mains-loss shutdown is protective and immediate, as is panelShutdown(). A command waits
    // out the minimum on-time, and the valve's minimum open time, because UV off drops the
    // valve's 12 V at the Viqua contact (FR-V10). Then it runs the interlock test (FR-UV9).
    if (mains_loss_) {
      powerUvOff(UvOffReason::MainsLoss, now);
    } else if (uvOffWait(now) == 0) {
      const bool test = canTest(now);
      powerUvOff(commandedOff(), now);
      if (test) {
        testing_      = true;
        test_since_   = now;
        keep_request_ = false;
        LOG_I(kTag, "interlock test limit_ms=%u", static_cast<unsigned>(testLimitMs()));
      }
    }
  }
}

void Interlock::stepValve(Now now) {
  if (testing_) {
    stepTest(now);
    return;
  }
  const ClosedReason blocker = interlockBlocker(now, false);

  if (valve_relay_) {
    // A blocker closes at once. Without one the close is planned, and waits (FR-V10).
    if (blocker != ClosedReason::None || (!wantValveOpen() && openHoldLeft(now) == 0)) {
      LOG_I(kTag, "valve closing reason=%s",
            blocker != ClosedReason::None ? wire(blocker) : "no_request");
      const bool uv_commanded_off = blocker == ClosedReason::UvNotReady && !uv_power_ &&
                                    uv_mode_ == UvMode::Off && !mains_loss_ && !anyLatch();
      closeValve(now, blocker == ClosedReason::None || uv_commanded_off);
    }
    return;
  }

  // Manual one-shot: a request waits only for UV on its way and the dwell (contract §4.2).
  // Anything else cancels it.
  if (request_active_ && openBlocker(now, true) != ClosedReason::None) {
    LOG_I(kTag, "open request cancelled reason=%s", wire(openBlocker(now, true)));
    cancelRequest();
  }

  if (openBlocker(now, false) == ClosedReason::None && wantValveOpen() && dwellOver(now)) {
    valve_relay_ = true;
    opened_at_   = now.mono_s;
    powered_     = false;
    power_seen_  = false;
    planned_     = commanded_;
    LOG_I(kTag, "valve open");
  }
}

// --- commands -----------------------------------------------------------------------------

CmdResult Interlock::uvCommand(UvCmd cmd, Now now, Source src) {
  if (cmd != UvCmd::Off && lockedOut(src)) return kLockedOut;
  UvMode target;
  switch (cmd) {
    case UvCmd::Off: target = UvMode::Off; break;
    case UvCmd::Auto:
      if (manual()) return {Result::Rejected, "control_mode"};
      target = UvMode::Auto;
      break;
    default: target = manual() ? UvMode::On : UvMode::Auto; break;  // `on` is `auto` in auto
  }
  if (target == UvMode::Off) {
    keep_request_ = false;
    if (uv_mode_ == UvMode::Off) uv_kept_off_ = true;
  }
  if (target == uv_mode_) return {Result::Ignored, ""};
  off_by_panel_ = target == UvMode::Off && src == Source::Panel;
  commanded_    = true;
  setUvMode(target);
  stepUv(now);
  stepValve(now);

  if (target == UvMode::Off) {
    if (uv_power_) return {Result::Deferred, uvOffWaitReason(now)};
    return {Result::Accepted, ""};
  }
  if (mains_loss_) return {Result::Deferred, "mains_loss"};
  if (!uv_power_) return {Result::Deferred, "uv_min_off_time"};
  return {Result::Accepted, ""};
}

CmdResult Interlock::valveCommand(ValveCmd cmd, Now now, Source src) {
  if (cmd != ValveCmd::Closed && lockedOut(src)) return kLockedOut;
  if (cmd == ValveCmd::Closed) {
    keep_request_ = false;
    if (valve_mode_ == ValveMode::Closed) valve_kept_shut_ = true;
    if (valve_mode_ == ValveMode::Closed && closed_by_cmd_ && !valve_relay_)
      return {Result::Ignored, ""};
    request_active_ = false;
    boot_hold_      = false;
    setValveMode(ValveMode::Closed, true);
    stepValve(now);
    if (testing_) return {Result::Deferred, "interlock_test"};  // it closes when the test ends
    if (valve_relay_) return {Result::Deferred, "valve_min_open"};
    return {Result::Accepted, ""};
  }

  if (cmd == ValveCmd::Auto && manual()) return {Result::Rejected, "control_mode"};
  if (cmd == ValveCmd::Auto) {
    if (valve_mode_ == ValveMode::Auto) return {Result::Ignored, ""};
    boot_hold_ = false;
    commanded_ = true;
    setValveMode(ValveMode::Auto, false);
    stepValve(now);
    return {Result::Accepted, ""};
  }

  if (!manual()) {
    // Auto control: as `auto`, but only if the valve can open within its dwell.
    const ClosedReason b = openBlocker(now, false);
    if (b != ClosedReason::None) return {Result::Rejected, interlock_reason(b)};
    boot_hold_ = false;
    commanded_ = true;
    setValveMode(ValveMode::Auto, false);
    stepValve(now);
    return {Result::Accepted, ""};
  }

  // Manual: one-shot through the interlock.
  if (valve_relay_ && valve_mode_ == ValveMode::OpenRequest && !testing_)
    return {Result::Ignored, ""};
  const ClosedReason wait = openBlocker(now, true);
  if (wait != ClosedReason::None) return {Result::Rejected, interlock_reason(wait)};
  boot_hold_      = false;
  commanded_      = true;
  request_active_ = true;
  setValveMode(ValveMode::OpenRequest, false);
  if (testing_) {  // UV is on its way back on: open once it's ready
    keep_request_ = true;
    return {Result::Deferred, "uv_min_off_time"};
  }
  stepValve(now);
  if (valve_relay_) return {Result::Accepted, ""};
  if (interlockBlocker(now, false) != ClosedReason::None) return {Result::Deferred, "uv_warming"};
  return {Result::Deferred, "valve_dwell"};
}

CmdResult Interlock::systemCommand(SystemCmd cmd, Now now, Source src) {
  if (cmd != SystemCmd::Off && lockedOut(src)) return kLockedOut;
  if (cmd == SystemCmd::Off) {
    keep_request_ = false;
    if (uv_mode_ == UvMode::Off) uv_kept_off_ = true;
    if (uv_mode_ == UvMode::Off && !request_active_) return {Result::Ignored, ""};
    boot_hold_ = false;
    // An open valve stays open until UV goes off, for the test. A request not yet met ends now.
    if (!valve_relay_) {
      request_active_ = false;
      if (valve_mode_ == ValveMode::OpenRequest) setValveMode(ValveMode::Closed, true);
    }
    return uvCommand(UvCmd::Off, now, src);
  }

  const ClosedReason l = latchReason();
  if (l != ClosedReason::None) return {Result::Rejected, interlock_reason(l)};
  if (manual()) {
    // A one-shot request would be cancelled at once by these, leaving UV on and no water.
    if (branchLost()) return {Result::Rejected, interlock_reason(ClosedReason::BranchLost)};
    if (mains_loss_) return {Result::Rejected, interlock_reason(ClosedReason::MainsLoss)};
    const bool warming =
        !seen_ready_ && since(now, uv_on_since_) < cfg_.u32(Key::UvWarmupTimeoutS);
    if (uv_power_ && !uvReady(now) && !warming)
      return {Result::Rejected, interlock_reason(ClosedReason::UvNotReady)};
  }

  const UvMode    uv    = manual() ? UvMode::On : UvMode::Auto;
  const ValveMode valve = manual() ? ValveMode::OpenRequest : ValveMode::Auto;
  const bool      same  = uv_mode_ == uv && valve_mode_ == valve &&
                    (!manual() || request_active_) && (!testing_ || keep_request_ || !manual());
  if (same) return {Result::Ignored, ""};
  boot_hold_ = false;
  commanded_ = true;
  setUvMode(uv);
  request_active_ = manual();
  setValveMode(valve, false);
  keep_request_ = testing_ && manual();
  stepUv(now);
  stepValve(now);
  if (mains_loss_) return {Result::Deferred, "mains_loss"};
  if (!uv_power_) return {Result::Deferred, "uv_min_off_time"};
  if (valve_relay_) return {Result::Accepted, ""};
  if (!uvReady(now)) return {Result::Deferred, "uv_warming"};
  return {Result::Deferred, "valve_dwell"};
}

// --- panel --------------------------------------------------------------------------------

CmdResult Interlock::panelLock(bool on) {
  if (on) keepOff();  // locked and off is off after a reset too
  if (locked_ == on) return {Result::Ignored, ""};
  locked_ = on;
  ++modes_rev_;
  LOG_W(kTag, "panel %s", on ? "locked" : "unlocked");
  return {Result::Accepted, ""};
}

void Interlock::panelShutdown(Now now) {
  LOG_W(kTag, "panel shutdown");
  off_by_panel_ = true;
  commanded_    = true;
  setUvMode(UvMode::Off);
  uv_kept_off_  = true;
  keep_request_ = false;
  if (testing_) endTest(TestResult::Inconclusive, 0, now);
  if (uv_power_) powerUvOff(UvOffReason::PanelShutdown, now);
  closeValve(now, true);
  request_active_ = false;
  if (valve_mode_ == ValveMode::OpenRequest) setValveMode(ValveMode::Closed, true);
}

void Interlock::panelEnable(Now now) {
  LOG_I(kTag, "panel enable");
  boot_hold_ = false;
  commanded_ = true;
  if (manual()) {
    setUvMode(UvMode::On);
    request_active_ = true;
    keep_request_   = testing_;
    setValveMode(ValveMode::OpenRequest, false);
  } else {
    setUvMode(UvMode::Auto);
    setValveMode(ValveMode::Auto, false);
  }
  stepUv(now);
  stepValve(now);
}

void Interlock::panelClear(Now now) {
  for (int l = 0; l < kLatchCount; ++l) {
    if (!latched_[l]) continue;
    latched_[l] = false;
    store_.clear(kLatchAlert[l]);
    alerts_.clearSafety(kLatchAlert[l], now);
    LOG_W(kTag, "panel clear %s", alerts::info(kLatchAlert[l]).wire_id);
  }
  // Fresh debounces: a condition still present latches again once it has held that long.
  circuit_timing_ = false;
  branch_timing_  = false;
}

// --- views --------------------------------------------------------------------------------

UvView Interlock::uvView(Now now) const {
  UvView v{};
  v.mode                = uv_mode_;
  v.power               = uv_power_;
  v.fault_latched       = latched_[kUvFault];
  v.sense_fault_latched = latched_[kUvSense];
  v.ready               = branchStable(now) ? (in_.not_ready ? 0 : 1) : -1;
  if (v.fault_latched || v.sense_fault_latched) {
    v.state = UvState::Fault;
  } else if (!uv_power_) {
    v.state = UvState::Off;
  } else if (uvReady(now)) {
    v.state = UvState::Ready;
  } else {
    v.state = UvState::Warming;
  }
  v.warmup_remaining_s = -1;
  if (uv_power_ && !seen_ready_) {
    uint32_t t = cfg_.u32(Key::UvWarmupTimeoutS), on = since(now, uv_on_since_);
    v.warmup_remaining_s = on >= t ? 0 : static_cast<int32_t>(t - on);
  }
  const bool want = wantUvPower();
  v.pending       = Pending::None;
  v.pending_s     = -1;
  if (want && !uv_power_) {
    uint32_t t = cfg_.u32(Key::UvMinOffS), off = since(now, uv_off_since_);
    v.pending   = Pending::On;
    v.pending_s = off >= t ? 0 : static_cast<int32_t>(t - off);
  } else if (!want && uv_power_) {
    v.pending   = Pending::Off;
    v.pending_s = static_cast<int32_t>(uvOffWait(now));
  }
  v.off_reason = uv_power_ ? UvOffReason::None : off_reason_;
  return v;
}

ValveView Interlock::valveView(Now now) const {
  ValveView v{};
  v.mode                  = valve_mode_;
  v.relay                 = valve_relay_;
  v.v12                   = branchStable(now) ? (in_.v12 ? 1 : 0) : -1;
  v.branch                = in_.branch;
  v.circuit_fault_latched = latched_[kCircuit];
  v.branch_fault_latched  = latched_[kBranch];
  if (v.circuit_fault_latched || v.branch_fault_latched) {
    v.state = ValveState::Fault;
  } else if (valve_relay_ && in_.v12) {
    v.state = ValveState::Open;
  } else {
    v.state = ValveState::Closed;
  }
  v.dwell_s = valve_relay_ || dwellOver(now) ? -1 : static_cast<int32_t>(dwellLeft(now));
  v.pending_close = testing_ || (valve_relay_ && !wantValveOpen());
  v.pending_s     = testing_          ? static_cast<int32_t>(testLeftS(now))
                    : v.pending_close ? static_cast<int32_t>(openHoldLeft(now))
                                      : -1;

  v.closed_reason = ClosedReason::None;
  if (!valve_relay_) {
    if (boot_hold_) {
      v.closed_reason = ClosedReason::Boot;
    } else if (valve_mode_ == ValveMode::Closed && closed_by_cmd_) {
      v.closed_reason = ClosedReason::Command;
    } else if (!wantValveOpen()) {
      v.closed_reason = ClosedReason::NoRequest;
    } else if (uv_mode_ == UvMode::Off) {
      v.closed_reason = ClosedReason::Command;  // in auto: UV is commanded off
    } else {
      v.closed_reason = interlockBlocker(now, false);  // None while only the dwell holds
    }
  }
  return v;
}

SystemView Interlock::systemView(Now now) const {
  SystemView v{};
  v.on      = uv_mode_ != UvMode::Off;
  v.locked  = locked_;
  v.planned = planned_;
  v.test    = test_;
  v.interlock_latched = latched_[kInterlock];
  v.phase_s = -1;
  if (anyLatch()) {
    v.phase = Phase::Fault;
  } else if (mains_loss_) {
    v.phase = Phase::MainsLoss;
  } else if (testing_) {
    v.phase   = Phase::Testing;
    v.phase_s = static_cast<int32_t>(testLeftS(now));
  } else if (!wantUvPower()) {
    v.phase = uv_power_ ? Phase::OffWait : Phase::Off;
    if (uv_power_) v.phase_s = static_cast<int32_t>(uvOffWait(now));
  } else if (!uv_power_) {
    v.phase   = Phase::UvWait;
    v.phase_s = uvView(now).pending_s;
  } else if (!uvReady(now)) {
    v.phase   = Phase::UvWarming;
    v.phase_s = uvView(now).warmup_remaining_s;
  } else if (valve_relay_) {
    v.phase = Phase::On;
  } else if (openBlocker(now, false) == ClosedReason::None && wantValveOpen()) {
    v.phase   = Phase::ValveWait;
    v.phase_s = static_cast<int32_t>(dwellLeft(now));
  } else {
    v.phase = Phase::ValveClosed;
  }
  return v;
}

PersistedModes Interlock::persistedModes() const {
  PersistedModes m;
  m.uv     = uv_mode_;
  m.locked = locked_;
  m.requested = valve_mode_ == ValveMode::OpenRequest;
  m.valve  = valve_mode_ == ValveMode::OpenRequest ? ValveMode::Closed : valve_mode_;
  return m;
}

}  // namespace aqualink::interlock

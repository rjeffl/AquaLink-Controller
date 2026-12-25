// SPDX-License-Identifier: MIT
//
// The logic task's model. Task FW-06. Arduino-free.
//
// "modes" layout: magic "AQMD" | version u8 | uv mode u8 | valve mode u8 | flags u8 |
// CRC-32 u32 over everything before it. Flags: bit 0 the panel lock, bit 1 an open request in
// force. Version 1 had no byte 7. In version 2 it was the panel hold that the lock replaced
// (FW-30): what was held becomes off, and unlocked. A missing record boots both modes at their
// defaults (UV off, valve closed) and is written at once. One that's there but can't be read does the
// same and raises `config_reset`: a lock in it is lost (FR-A10). So does a missing one if any other
// record exists. Firmware that only wrote it with the first change can leave a unit like that: it's
// told once, and off and unlocked is what it had.
//
// "iltest" layout: magic "AQIT" | version u8 | result u8 | drop_ms u32 | unix_s u64 | CRC-32 u32
// over everything before it. An unreadable one reads as never run.

#include "logic/controller.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "log/log.h"
#include "logic/features.h"

namespace aqualink::controller {

namespace {

constexpr const char* kTag = "ctl";

constexpr uint8_t kMagic[4]    = {'A', 'Q', 'M', 'D'};
constexpr uint8_t kVersion     = 3;
constexpr size_t  kModesLen    = 4 + 1 + 1 + 1 + 1 + 4;
constexpr size_t  kModesLenV1  = kModesLen - 1;
constexpr uint8_t kLocked = 1, kRequested = 2;
// Version 2's byte 7.
constexpr uint8_t kV2HoldValve = 1, kV2HoldSystem = 2;

// Retries of a failed write: 5 s, doubling to 5 min. The alert comes with the third failure, 15 s in.
constexpr uint32_t kRetryMinS  = 5;
constexpr uint32_t kRetryMaxS  = 300;
constexpr uint8_t  kFailsAlert = 3;

// `save_failed`, the most important first.
constexpr char kLatchNotSaved[] = "Fault latch not saved. A power cut may lose it";
constexpr char kClearNotSaved[] = "Fault clear not saved. A power cut may undo it";
constexpr char kModesNotSaved[] = "On/off and lock not saved. A power cut may undo them";

constexpr uint8_t kTestMagic[4] = {'A', 'Q', 'I', 'T'};
constexpr uint8_t kTestVersion  = 1;
constexpr size_t  kTestLen      = 4 + 1 + 1 + 4 + 8 + 4;

void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

}  // namespace

const char* wire(BootReason r) {
  switch (r) {
    case BootReason::PowerOn:  return "power_on";
    case BootReason::Watchdog: return "watchdog";
    case BootReason::Panic:    return "panic";
    case BootReason::Brownout: return "brownout";
    case BootReason::Software: return "software";
    case BootReason::Other:    return "other";
  }
  return "other";
}

const char* wire(Baseline b) {
  switch (b) {
    case Baseline::PumpStart:   return "pump_start";
    case Baseline::PumpCurrent: return "pump_current";
    case Baseline::AwayDecay:   return "away_decay";
    case Baseline::DpOffset:    return "dp_offset";
    case Baseline::Count:       break;
  }
  return "";
}

Controller::Controller(config::Config& cfg, storage::Backend& backend,
                       alerts::AlertRegistry& alerts)
    : cfg_(cfg),
      be_(backend),
      alerts_(alerts),
      latches_(backend),
      ilk_(cfg, latches_, alerts),
      lamp_(cfg, backend, alerts),
      spares_(cfg),
      analog_(cfg, alerts),
      pressure_(cfg, backend, alerts, analog_),
      droplet_(cfg),
      pump_(cfg, backend, alerts, analog_),
      temperature_(cfg, alerts, analog_),
      power_(cfg, backend, alerts),
      leaks_(cfg, backend, alerts) {}

void Controller::Retry::failed(uint32_t mono_s) {
  uint32_t wait = kRetryMinS;
  for (uint8_t i = 0; i < fails && wait < kRetryMaxS; ++i) wait *= 2;
  if (fails < UINT8_MAX) ++fails;
  at = mono_s + (wait < kRetryMaxS ? wait : kRetryMaxS);
}

bool Controller::anyOtherRecord() const {
  for (const char* key : {storage::ConfigStore::kKey, storage::LatchStore::kKey, kTestKey,
                          lamp::Lamp::kKey, pressure::Pipeline::kKey}) {
    uint8_t b;
    size_t  len = 0;
    if (be_.read(key, &b, 1, &len) || len != 0) return true;
  }
  return false;
}

interlock::PersistedModes Controller::loadModes(bool* unreadable) {
  *unreadable = false;
  interlock::PersistedModes m;
  uint8_t buf[kModesLen];
  size_t  len = 0;
  if (!be_.read(kModesKey, buf, sizeof buf, &len)) {
    if (len != 0) {
      LOG_E(kTag, "modes record unreadable len=%u: off, unlocked", static_cast<unsigned>(len));
      *unreadable = true;
    }
    m.missing    = len == 0;
    m.unreadable = len != 0;
    return m;
  }
  const bool v1 = len == kModesLenV1 && buf[4] == 1;
  const bool v2 = len == kModesLen && buf[4] == 2;
  if ((!v1 && !v2 && (len != kModesLen || buf[4] != kVersion)) || std::memcmp(buf, kMagic, 4) != 0 ||
      get32(buf + len - 4) != storage::crc32(buf, len - 4) ||
      buf[5] > static_cast<uint8_t>(interlock::UvMode::Auto) ||
      buf[6] > static_cast<uint8_t>(interlock::ValveMode::Auto) ||
      (!v1 && buf[7] > (v2 ? kV2HoldSystem : kLocked | kRequested))) {
    LOG_E(kTag, "modes record corrupt: off, unlocked");
    *unreadable  = true;
    m.unreadable = true;
    return m;
  }
  m.uv    = static_cast<interlock::UvMode>(buf[5]);
  m.valve = static_cast<interlock::ValveMode>(buf[6]);
  if (v2) {
    // The hold kept these off by itself, whatever the modes said.
    if (buf[7] == kV2HoldSystem) m.uv = interlock::UvMode::Off;
    if (buf[7] == kV2HoldValve) m.valve = interlock::ValveMode::Closed;
  } else if (!v1) {
    m.locked    = (buf[7] & kLocked) != 0;
    m.requested = (buf[7] & kRequested) != 0;
  }
  return m;
}

// `at_once`: whatever the retry interval says. A new change is always tried at once.
void Controller::saveModes(Now now, bool at_once) {
  if (!modesUnsaved()) return;
  if (!at_once && ilk_.modesRevision() == tried_modes_rev_ &&
      (!retryAllowed() || modes_retry_.wait(now.mono_s))) {
    return;
  }
  persistModes(now);
}

bool Controller::persistModes(Now now) {
  const interlock::PersistedModes m = ilk_.persistedModes();
  uint8_t buf[kModesLen];
  std::memcpy(buf, kMagic, 4);
  buf[4] = kVersion;
  buf[5] = static_cast<uint8_t>(m.uv);
  buf[6] = static_cast<uint8_t>(m.valve);
  buf[7] = static_cast<uint8_t>((m.locked ? kLocked : 0) | (m.requested ? kRequested : 0));
  put32(buf + kModesLen - 4, storage::crc32(buf, kModesLen - 4));
  tried_modes_rev_ = ilk_.modesRevision();
  if (be_.write(kModesKey, buf, sizeof buf)) {
    saved_modes_rev_ = tried_modes_rev_;
    modes_dirty_     = false;
    modes_retry_     = Retry{};
    ++modes_writes_;
    updateSaveAlert(now);
    LOG_I(kTag, "modes saved uv=%s valve=%s locked=%d", interlock::wire(m.uv),
          interlock::wire(m.valve), m.locked);
    return true;
  }
  modes_retry_.failed(now.mono_s);
  LOG_E(kTag, "modes write failed count=%u", static_cast<unsigned>(modes_retry_.fails));
  updateSaveAlert(now);
  return false;
}

// No flash write between an interlock test and the relay, or ahead of a valve change that the io task
// doesn't have yet: a retry can wait for the next tick, and the relay can't. The change may have come
// from a command, before this tick.
bool Controller::retryAllowed() const {
  return !ilk_.testing() && ilk_.outputs().valve_relay == driven_valve_;
}

// The interlock has already tried each change once, as it made it: a failure of that counts here,
// and the retries follow.
void Controller::saveLatches(Now now, bool at_once) {
  if (latches_.unsaved() && latches_.writeFailures() != seen_latch_fails_) {
    latch_retry_.failed(now.mono_s);
  }
  if (latches_.unsaved() && (at_once || (retryAllowed() && !latch_retry_.wait(now.mono_s))) &&
      !latches_.save()) {
    latch_retry_.failed(now.mono_s);
  }
  seen_latch_fails_ = latches_.writeFailures();
  if (!latches_.unsaved()) latch_retry_ = Retry{};
  updateSaveAlert(now);
}

// One alert for both records, so one that recovers can't hide the other.
void Controller::updateSaveAlert(Now now) {
  const char* why = nullptr;
  if (latch_retry_.fails >= kFailsAlert) {
    why = latches_.latchUnsaved() ? kLatchNotSaved : kClearNotSaved;
  } else if (modes_retry_.fails >= kFailsAlert) {
    why = kModesNotSaved;
  }
  if (why == save_alert_) return;
  // Something else is at stake now, so it notifies again, even if the last one was acknowledged.
  if (save_alert_ != nullptr && why != nullptr) alerts_.resolve(alerts::AlertId::SaveFailed, now);
  save_alert_ = why;
  if (why != nullptr) {
    alerts_.raise(alerts::AlertId::SaveFailed, alerts::Severity::Warning, why, now);
  } else {
    alerts_.resolve(alerts::AlertId::SaveFailed, now);
  }
}

void Controller::loadTest() {
  uint8_t buf[kTestLen];
  size_t  len = 0;
  if (!be_.read(kTestKey, buf, sizeof buf, &len)) {
    if (len != 0) LOG_W(kTag, "interlock test record unreadable: forgotten");
    return;
  }
  if (len != kTestLen || std::memcmp(buf, kTestMagic, 4) != 0 || buf[4] != kTestVersion ||
      get32(buf + kTestLen - 4) != storage::crc32(buf, kTestLen - 4) ||
      buf[5] > static_cast<uint8_t>(interlock::TestResult::Inconclusive)) {
    LOG_W(kTag, "interlock test record corrupt: forgotten");
    return;
  }
  interlock::TestRecord t;
  t.result  = static_cast<interlock::TestResult>(buf[5]);
  t.drop_ms = get32(buf + 6);
  t.unix_s  = static_cast<int64_t>(static_cast<uint64_t>(get32(buf + 14)) << 32 | get32(buf + 10));
  ilk_.restoreTest(t);
}

bool Controller::persistTest() {
  const interlock::TestRecord& t = ilk_.lastTest();
  uint8_t buf[kTestLen];
  std::memcpy(buf, kTestMagic, 4);
  buf[4] = kTestVersion;
  buf[5] = static_cast<uint8_t>(t.result);
  put32(buf + 6, t.drop_ms);
  const uint64_t ts = static_cast<uint64_t>(t.unix_s);
  put32(buf + 10, static_cast<uint32_t>(ts));
  put32(buf + 14, static_cast<uint32_t>(ts >> 32));
  put32(buf + kTestLen - 4, storage::crc32(buf, kTestLen - 4));
  if (!be_.write(kTestKey, buf, sizeof buf)) {
    LOG_E(kTag, "interlock test write failed");
    test_retry_.failed(now_.mono_s);
    return false;
  }
  test_retry_     = Retry{};
  saved_test_rev_ = ilk_.testRevision();
  return true;
}

void Controller::begin(BootReason reason, const storage::LoadReport& cfg_report, Now now,
                       const warm::Boot& boot) {
  boot_reason_ = reason;
  started_     = false;
  di_          = DiFrame{0, 0};
  now_         = now;
  features::apply(cfg_, alerts_, now);  // before anything raises

  bool                            unreadable = false;
  const interlock::PersistedModes stored     = loadModes(&unreadable);
  // Before anything below writes a record.
  const bool modes_lost =
      unreadable || (stored.missing && (cfg_report.status != storage::LoadStatus::FirstBoot ||
                                        anyOtherRecord()));
  loadTest();
  saved_test_rev_ = ilk_.testRevision();
  modes_retry_ = test_retry_ = latch_retry_ = Retry{};
  save_alert_       = nullptr;
  seen_latch_fails_ = latches_.writeFailures();
  ilk_.begin(stored, now, boot.start);  // may write a latch that only the reset's record had
  // begin() may change the modes (manual control, contract §4.0): store what's in force.
  saved_modes_rev_ = begin_modes_rev_ = ilk_.modesRevision();
  begin_latches_   = ilk_.latchMask();
  driven_valve_    = ilk_.outputs().valve_relay;
  const interlock::PersistedModes in_force = ilk_.persistedModes();
  modes_dirty_ =
      stored.uv != in_force.uv || stored.valve != in_force.valve ||
      stored.locked != in_force.locked ||
      stored.requested != in_force.requested || stored.missing || stored.unreadable;
  saveModes(now, true);
  saveLatches(now);

  const interlock::Outputs held = ilk_.outputs();
  spares_.begin(boot.hold_spares);
  held_spares_ = spares_.on();
  holding_     = held.uv_power || held_spares_ != 0;
  uv_did_      = held.uv_power ? warm::UvDid::Held : warm::UvDid::Off;
  reset_why_   = boot.reason;
  const bool keep_valve = boot.start.hold_valve || boot.start.resume;
  if (held.valve_relay) {
    valve_did_ = warm::ValveDid::Held;
  } else if (keep_valve && !ilk_.anyLatch()) {
    valve_did_ = warm::ValveDid::Reopening;
  } else {
    valve_did_ = warm::ValveDid::Closed;
    if (keep_valve) reset_why_ = warm::Reason::Latched;  // flash had a latch the record didn't
  }
  // Nothing was kept back if the setting wouldn't have kept it.
  if ((reset_why_ == warm::Reason::ColdBoot || reset_why_ == warm::Reason::NoRecord) &&
      cfg_.uvReset() == config::UvReset::Off) {
    reset_why_ = warm::Reason::None;
  }
  for (size_t i = 0; i < warm::kPriorCrashes; ++i) {
    crash_age_s_[i] = boot.record.crash_age_s[i];
  }

  lamp_.begin(now, held.uv_power);
  pressure_.begin(now);
  pump_.begin(now);
  power_.begin(now, held.uv_power);
  requestMainsLoss(power_.shutdown());  // one in force before the reset still is
  leaks_.begin(now);

  if (reason == BootReason::Watchdog || reason == BootReason::Panic ||
      reason == BootReason::Brownout) {
    char msg[alerts::kReasonCap];
    const bool loop = boot.start.crash_loop;
    std::snprintf(msg, sizeof msg, loop ? "Crash loop (%s): UV off, valve closed" : "Boot reason %s",
                  wire(reason));
    alerts_.raise(alerts::AlertId::UnexpectedReset,
                  loop ? alerts::Severity::Alarm : alerts::Severity::Warning, msg, now);
  }
  if (modes_lost) {
    alerts_.raise(alerts::AlertId::ConfigReset, alerts::Severity::Warning,
                  unreadable ? "Saved on/off and lock unreadable: check both"
                             : "Saved on/off and lock missing: check both",
                  now);
  }
  if (cfg_report.warn) {
    alerts_.raise(alerts::AlertId::ConfigReset, alerts::Severity::Warning, cfg_report.reason,
                  now);
  }
  LOG_I(kTag, "begin boot=%s control=%s latched=%d", wire(reason),
        config::wire(cfg_.controlMode()), ilk_.anyLatch());
  LOG_I(kTag, "reset uv=%s valve=%s reason=%s", warm::wire(uv_did_), warm::wire(valve_did_),
        warm::wire(reset_why_));
}

interlock::Inputs Controller::mapInputs(const DiFrame& di) const {
  // An invalid input reads as its safe state (see the header).
  auto on = [&](uint8_t bit) { return (di.valid & bit) && (di.levels & bit); };
  interlock::Inputs in{};
  in.v12       = on(kDiV12);
  in.not_ready = !(di.valid & kDiNotReady) || (di.levels & kDiNotReady);
  in.branch    = on(kDiBranch);
  in.mains_loss = features::mains_loss_hold(cfg_, mains_loss_request_);
  return in;
}

void Controller::tick(const DiFrame& di, Now now) {
  di_  = di;
  now_ = now;
  features::apply(cfg_, alerts_, now);
  spares_.enforce();
  if (!started_) {
    if ((di.valid & kDiInterlock) != kDiInterlock) {
      if (holding_ && now.mono_s >= warm::kValidateS) {
        LOG_E(kTag, "not validated in %u s valid=0x%02x", static_cast<unsigned>(warm::kValidateS),
              di.valid);
        if (uv_did_ == warm::UvDid::Held) {
          ilk_.dropHeld(now);
          lamp_.tick(false, now);
        }
        spares_.allOff();
        holding_   = false;
        uv_did_    = warm::UvDid::Off;
        valve_did_ = warm::ValveDid::Closed;
        reset_why_ = warm::Reason::NotValidated;
      }
      saveModes(now);  // an off can come before the inputs do, or without them
      saveLatches(now);
      driven_valve_ = ilk_.outputs().valve_relay;
      return;  // relays stay off, or as held
    }
    started_ = true;
    holding_ = false;
    LOG_I(kTag, "inputs settled levels=0x%02x", di.levels);
  }
  ilk_.tick(mapInputs(di), now);
  lamp_.tick(ilk_.outputs().uv_power, now);
  followReopen();
  saveLatches(now);
  saveModes(now);
  // The end of a test closes the valve, so its result waits for the next tick.
  if (ilk_.testRevision() != saved_test_rev_ && retryAllowed() && !test_retry_.wait(now.mono_s)) {
    persistTest();
  }
  driven_valve_ = ilk_.outputs().valve_relay;
}

// --- the feature modules ------------------------------------------------------------------
// Nothing in this section reaches the interlock, except mainsTick()'s decision (FR-PW4).

bool Controller::measures(config::Feature f) const { return features::measures(cfg_, f); }

// The Waveshare's shared health (sensors/analog.h), as contract §5.4 lists `modbus_comm`.
bool Controller::analogMeasures() const {
  return measures(config::Feature::Pressure) || measures(config::Feature::Pump) ||
         measures(config::Feature::Temperature);
}

// The features of `transducer_rail` (§5.4). The CT doesn't use the rail.
bool Controller::railWatched() const {
  return measures(config::Feature::Pressure) || measures(config::Feature::Temperature);
}

bool Controller::leaksMeasure() const {
  return measures(config::Feature::Droplet) || measures(config::Feature::Pressure);
}

void Controller::analogFrame(const analog::Frame& f) {
  if (!analogMeasures()) return;
  analog_.sample(f);
  if (measures(config::Feature::Pressure)) pressure_.sample(f);
  if (measures(config::Feature::Pump)) pump_.sample(f);
  if (measures(config::Feature::Temperature)) temperature_.sample(f);
  capture_.sample(f);
}

// Each module before the ones that read it.
void Controller::featureTick(uint32_t t_ms, Now now) {
  if (analogMeasures()) analog_.tick(t_ms, now);
  if (measures(config::Feature::Droplet)) dropletTick(t_ms, now);
  if (measures(config::Feature::Pump)) pumpTick(t_ms, now);
  if (measures(config::Feature::Pressure)) pressureTick(now);
  if (measures(config::Feature::Temperature)) temperatureTick(t_ms, now);
  if (measures(config::Feature::Mains)) mainsTick(t_ms, now);
  if (leaksMeasure()) leaksTick(t_ms, now);
  if (measures(config::Feature::Droplet)) drawdownTick(t_ms);
  if (analogMeasures()) captureTick(t_ms, now);
}

void Controller::dropletMessage(const droplet::Message& m, Now now) {
  if (measures(config::Feature::Droplet)) droplet_.message(m, now);
}

void Controller::dropletTick(uint32_t t_ms, Now now) {
  droplet::Inputs in;
  in.t_ms = t_ms;
  if (measures(config::Feature::Pressure)) {
    const pressure::View v = pressure_.view();
    if (v.dp_valid) in.dp_psi = v.dp;
    if (v.p[0].valid) in.p1_slope = v.p[0].slope;
    if (v.p[1].valid) in.p2_slope = v.p[1].slope;
  }
  droplet_.tick(in, now);
}

void Controller::pumpTick(uint32_t t_ms, Now now) {
  pump::Inputs in;
  in.t_ms = t_ms;
  in.di4  = pumpDi4();
  in.pressure = measures(config::Feature::Pressure);
  if (in.pressure) {
    const pressure::Channel p1 = pressure_.view().p[0];
    if (p1.valid) in.p1_psi = p1.psi;
  }
  pump_.tick(in, now);
}

void Controller::pressureTick(Now now) {
  pressure::Inputs in;
  const int8_t     pump = pumpOn();
  in.pump = pump < 0 ? pressure::Pump::Unknown : pump ? pressure::Pump::On : pressure::Pump::Off;
  if (measures(config::Feature::Droplet)) {
    const droplet::View d = droplet_.view();
    in.droplet_fresh      = d.fresh == 1;
    in.flow_gpm           = d.flow_gpm;
  }
  pressure_.tick(in, now);
}

void Controller::temperatureTick(uint32_t t_ms, Now now) { temperature_.tick(t_ms, now); }

void Controller::boardReading(const power::Board& b, uint32_t t_ms) {
  if (measures(config::Feature::Mains)) power_.board(b, t_ms);
}

// SAFETY-CRITICAL: the one call that lets a feature close the valve and cut UV. The next tick() acts on
// it. shutdown() is only true with `mains` at `on`, and features::mains_loss_hold() checks that again.
void Controller::mainsTick(uint32_t t_ms, Now now) {
  power::Inputs in;
  in.t_ms = t_ms;
  in.di3  = !(di_.valid & kDiMains) ? -1 : (di_.levels & kDiMains) ? 1 : 0;
  in.may_write = retryAllowed();
  power_.tick(in, now);
  requestMainsLoss(power_.shutdown());
}

void Controller::leaksTick(uint32_t t_ms, Now now) {
  leaks::Inputs in;
  in.t_ms    = t_ms;
  in.pump_on = pumpOn();
  if (measures(config::Feature::Droplet)) in.droplet = droplet_.view();
  if (measures(config::Feature::Pressure)) in.pressure = pressure_.view();
  in.valve_powered = ilk_.valveView(now).state == interlock::ValveState::Open;
  const interlock::Outputs o = outputs();
  in.away       = away_;
  // A mains-loss shutdown sets the UV mode to off in `manual`, but nobody turned the system off. After a
  // reset the reason is the boot, so the shutdown itself has to say so. That can't tell a user's off from before
  // the reset: a shutdown then cuts its away test short. And once the shutdown is over, a system that's off
  // since a boot counts as turned off, as after any boot.
  const interlock::UvOffReason why = ilk_.uvView(now).off_reason;
  const bool by_shutdown = why == interlock::UvOffReason::MainsLoss ||
                           (why == interlock::UvOffReason::Boot && power_.shutdown());
  in.system_off = !ilk_.systemOn() && !o.uv_power && !o.valve_relay && !by_shutdown;
  leaks_.tick(in, now);
}

void Controller::captureTick(uint32_t t_ms, Now now) { capture_.tick(t_ms, now); }

// After leaksTick(), so its draw is this tick's.
void Controller::drawdownTick(uint32_t t_ms) {
  commission::Drawdown::Inputs in;
  in.t_ms    = t_ms;
  in.pump_on = pumpOn();
  in.droplet = droplet_.view();
  if (measures(config::Feature::Pressure)) {
    const pressure::Channel p1 = pressure_.view().p[0];
    if (p1.valid) in.p1_psi = p1.psi;
  }
  in.spoiled = leaks_.hydrantOn() || leaks_.view().unmetered_draw == 1;
  drawdown_.tick(in);
}

// `f` has just gone off.
void Controller::stopFeature(config::Feature f, Now now) {
  switch (f) {
    case config::Feature::Pressure:
      pressure_.flush(now);  // nothing ticks it from here on
      pressure_.stop(now);
      break;
    case config::Feature::Pump:
      pump_.flush(now);
      pump_.stop(now);
      break;
    case config::Feature::Mains:
      power_.stop(now, retryAllowed());  // saves too
      requestMainsLoss(power_.shutdown());  // or it would fire again at the change back to `on`
      break;
    case config::Feature::Droplet:
      droplet_.stop(now);
      drawdown_.cancel("droplet went off");
      break;
    case config::Feature::Temperature: temperature_.stop(now); break;
    case config::Feature::Count:       break;
  }
  if (leaksMeasure()) {
    leaks_.featureOff(now);
  } else {
    leaks_.stop(now);
  }
  if (!analogMeasures()) {
    capture_.stop(now);
    analog_.stop(now);
  }
}

bool Controller::forgetFeatures(Now now) {
  bool ok = pressure_.forget(now);
  ok      = pump_.forget(now) && ok;
  ok      = power_.forget(now, retryAllowed()) && ok;
  ok      = leaks_.forget(now) && ok;
  ok      = capture_.forget(now) && ok;
  return ok;
}

bool Controller::flushFeatures(Now now) {
  bool ok = pressure_.flush(now);
  ok      = pump_.flush(now) && ok;
  ok      = power_.flush(now) && ok;
  ok      = leaks_.flush(now) && ok;
  capture_.end(capture::End::Restart);  // `store` has 500 ms to save the last of it
  return ok;
}

void Controller::viewFeatures(Snapshot* s) const {
  if (measures(config::Feature::Pressure)) s->pressure = pressure_.view();
  if (measures(config::Feature::Droplet)) s->droplet = droplet_.view();
  if (measures(config::Feature::Pump)) s->pump = pump_.view();
  if (measures(config::Feature::Temperature)) s->temperature = temperature_.view();
  if (measures(config::Feature::Mains)) s->power = power_.view();
  if (leaksMeasure()) s->leaks = leaks_.view();
  s->capture = capture_.view();
}

int8_t Controller::pumpDi4() const {
  const bool branch = (di_.valid & kDiBranch) && (di_.levels & kDiBranch);
  return !(di_.valid & kDiPump) || !branch ? -1 : (di_.levels & kDiPump) ? 1 : 0;
}

// FR-WP2: DI 4 until the feature is `on` and the CT is being read.
int8_t Controller::pumpOn() const {
  if (cfg_.feature(config::Feature::Pump) == config::FeatureMode::On) {
    const pump::View v = pump_.view();
    if (v.source == pump::Source::Ct) return v.running;
  }
  return pumpDi4();
}

interlock::Outputs Controller::outputs() const {
  const interlock::Outputs o = ilk_.outputs();
  if (started_) return o;
  // Before the first evaluation nothing turns on: a held relay may only stay on or go off.
  return interlock::Outputs{holding_ && uv_did_ == warm::UvDid::Held && o.uv_power,
                            holding_ && valve_did_ == warm::ValveDid::Held && o.valve_relay};
}

// The same rule for K2-K4: until the first evaluation, only those held.
uint8_t Controller::spareRelays() const {
  if (started_) return spares_.on();
  return holding_ ? spares_.on() & held_spares_ : 0;
}

// `reopening` ends when the valve opens, or when something cancels the request.
void Controller::followReopen() {
  if (valve_did_ != warm::ValveDid::Reopening) return;
  if (ilk_.outputs().valve_relay) {
    valve_did_ = warm::ValveDid::Reopened;
  } else if (!ilk_.openWanted() || ilk_.anyLatch() || !ilk_.systemOn()) {
    valve_did_ = warm::ValveDid::Closed;
  }
}

warm::Record Controller::warmRecord(Now now) const {
  warm::Record r;
  r.uv_reset    = cfg_.uvReset();
  r.valve_reset = cfg_.valveReset();
  r.latches     = ilk_.latchMask();
  for (size_t i = 0; i < warm::kPriorCrashes; ++i) r.crash_age_s[i] = crash_age_s_[i];
  warm::age(r.crash_age_s, now.mono_s);
  r.spares = spareRelays();
  r.carry  = ilk_.carry(now);
  if (!started_) {  // the relays as outputs() has them
    const interlock::Outputs o = outputs();
    r.carry.uv_power    = o.uv_power;
    r.carry.valve_relay = o.valve_relay;
  }
  return r;
}

// A change at the panel is saved at once, not on the next tick (FR-A10).
interlock::CmdResult Controller::uvCommand(interlock::UvCmd cmd, Now now, interlock::Source src) {
  const interlock::CmdResult r = ilk_.uvCommand(cmd, now, src);
  if (src == interlock::Source::Panel) saveModes(now);
  return r;
}

interlock::CmdResult Controller::valveCommand(interlock::ValveCmd cmd, Now now,
                                              interlock::Source src) {
  const interlock::CmdResult r = ilk_.valveCommand(cmd, now, src);
  if (src == interlock::Source::Panel) saveModes(now);
  return r;
}

interlock::CmdResult Controller::systemCommand(interlock::SystemCmd cmd, Now now,
                                               interlock::Source src) {
  const interlock::CmdResult r = ilk_.systemCommand(cmd, now, src);
  if (src == interlock::Source::Panel) saveModes(now);
  return r;
}

interlock::CmdResult Controller::settingCommand(const config::SettingChange& c, Now now) {
  using config::Setting;
  using interlock::Result;
  const interlock::CmdResult same{Result::Ignored, ""}, done{Result::Accepted, ""};
  switch (c.setting) {
    case Setting::ControlMode: {
      const auto m = static_cast<config::ControlMode>(c.value);
      if (cfg_.controlMode() == m) return same;
      setControlMode(m);
      return done;
    }
    case Setting::UvReset: {
      const auto v = static_cast<config::UvReset>(c.value);
      if (cfg_.uvReset() == v) return same;
      setUvReset(v);
      return done;
    }
    case Setting::ValveReset: {
      const auto v = static_cast<config::ValveReset>(c.value);
      if (cfg_.valveReset() == v) return same;
      setValveReset(v);
      return done;
    }
    case Setting::Feature: {
      const auto m = static_cast<config::FeatureMode>(c.value);
      if (cfg_.feature(c.feature) == m) return same;
      setFeature(c.feature, m, now);
      return done;
    }
    case Setting::Spare: {
      const bool on = c.value != 0;
      if (cfg_.spareEnabled(c.spare) == on) return same;
      setSpareEnabled(c.spare, on);
      return done;
    }
    case Setting::Alert: {
      const auto n = static_cast<config::AlertNotify>(c.value);
      if (alerts::info(c.alert).cls == alerts::AlertClass::Safety) {
        return {Result::Rejected, "requires_panel"};
      }
      if (cfg_.alertNotify(c.alert) == n) return same;
      if (!setAlertNotify(c.alert, n, now)) return {Result::Rejected, "unknown_value"};
      return done;
    }
  }
  return {Result::Rejected, "unknown_value"};
}

interlock::CmdResult Controller::spareCommand(config::Spare relay, bool on) {
  return spares_.command(relay, on);
}

void Controller::setSpareEnabled(config::Spare s, bool on) {
  if (cfg_.spareEnabled(s) == on) return;
  cfg_.setSpareEnabled(s, on);
  spares_.enforce();
  LOG_I(kTag, "spare %s=%s", config::wire(s), on ? "enabled" : "disabled");
}

bool Controller::lampReplaced(Now now) { return lamp_.replaced(now); }

interlock::CmdResult Controller::hydrantCommand(bool on, Now now) {
  const bool was = leaks_.hydrantOn();
  if (!leaks_.hydrant(on, now)) return {interlock::Result::Rejected, "disabled"};
  return {on || was ? interlock::Result::Accepted : interlock::Result::Ignored, ""};
}
// New cartridges: the next quiet period seeds the median (FR-P7). `accepted` as resetBaseline() is.
interlock::CmdResult Controller::filterReplaced(Now now) {
  LOG_I(kTag, "filter replaced: auto-zero starts again");
  pressure_.forget(now);
  return {interlock::Result::Accepted, ""};
}
// Reset at once, even if the write fails: that's logged and tried again, as for the lamp.
interlock::CmdResult Controller::resetBaseline(Baseline b, Now now) {
  switch (b) {
    case Baseline::PumpStart:   pump_.resetStart(now);   break;
    case Baseline::PumpCurrent: pump_.resetCurrent(now); break;
    case Baseline::DpOffset:    pressure_.forget(now);   break;
    case Baseline::AwayDecay:   leaks_.resetBaseline(now); break;
    case Baseline::Count:       return {interlock::Result::Rejected, "unknown_value"};
  }
  return {interlock::Result::Accepted, ""};
}

interlock::CmdResult Controller::captureStart(uint32_t window_s, Now now) {
  using interlock::Result;
  switch (capture_.start(window_s, analogMeasures(), now)) {
    case capture::Refused::Disabled: return {Result::Rejected, "disabled"};
    case capture::Refused::Busy:     return {Result::Rejected, "busy"};
    case capture::Refused::Full:     return {Result::Rejected, "full"};
    case capture::Refused::No:       break;
  }
  return {Result::Accepted, ""};
}

bool Controller::hookMeasures(commission::Hook h) const {
  switch (h) {
    case commission::Hook::Pump:     return measures(config::Feature::Pump);
    case commission::Hook::Drawdown: return measures(config::Feature::Droplet);
    case commission::Hook::Decay:    return measures(config::Feature::Pressure);
  }
  return false;
}

interlock::CmdResult Controller::commissionStart(commission::Hook h, Now now) {
  if (!hookMeasures(h)) return {interlock::Result::Rejected, "disabled"};
  switch (h) {
    case commission::Hook::Pump:
      resetBaseline(Baseline::PumpStart, now);
      return resetBaseline(Baseline::PumpCurrent, now);
    case commission::Hook::Drawdown:
      drawdown_.start();
      break;
    case commission::Hook::Decay: return resetBaseline(Baseline::AwayDecay, now);
  }
  return {interlock::Result::Accepted, ""};
}

bool Controller::commissionShow(commission::Hook h, size_t i, char* out, size_t cap) const {
  if (!hookMeasures(h)) {
    if (i == 0) std::snprintf(out, cap, "not measured: its feature is off");
    return i == 0;
  }
  switch (h) {
    case commission::Hook::Pump: {
      const diagnostics::Sample* s = nullptr;
      const size_t               n = pump_.startProfile(&s);
      return commission::show_pump(pump_.view(), s, n, i, out, cap);
    }
    case commission::Hook::Drawdown: return commission::show_drawdown(drawdown_, i, out, cap);
    case commission::Hook::Decay:    return commission::show_decay(leaks_.view(), i, out, cap);
  }
  return false;
}

alerts::AckResult Controller::ack(alerts::AlertId id, alerts::AckSource src, Now now) {
  return alerts_.ack(id, src, now);
}

size_t Controller::ackAllInfo(alerts::AckSource src, Now now) {
  return alerts_.ackAllInfo(src, now);
}

void Controller::setControlMode(config::ControlMode m) {
  if (cfg_.controlMode() == m) return;
  cfg_.setControlMode(m);
  LOG_I(kTag, "control_mode=%s", config::wire(m));
}

void Controller::setFeature(config::Feature f, config::FeatureMode m, Now now) {
  if (cfg_.feature(f) == m) return;
  const bool rail = railWatched();
  cfg_.setFeature(f, m);
  if (m == config::FeatureMode::Off) stopFeature(f, now);
  if (!rail && railWatched()) analog_.rewatchRail();
  if (f == config::Feature::Mains && m == config::FeatureMode::On && !power_.shutdown()) {
    // The notice that `observe` listed isn't true at `on`: withdrawn here, or apply() would send it. With a
    // shutdown in force the alert is a true one: `observe` and back came between two ticks.
    alerts_.setSuppressed(alerts::AlertId::MainsLossShutdown, true, now);
  }
  features::apply(cfg_, alerts_, now);
  LOG_I(kTag, "feature %s=%s", config::wire(f), config::wire(m));
}

bool Controller::setAlertNotify(alerts::AlertId id, config::AlertNotify n, Now now) {
  if (!cfg_.setAlertNotify(id, n)) return false;
  features::apply(cfg_, alerts_, now);
  LOG_I(kTag, "alert %s=%s", alerts::info(id).wire_id, config::wire(n));
  return true;
}

interlock::CmdResult Controller::configCommand(const config::Change* changes, size_t n) {
  using interlock::Result;
  bool same = true;
  for (size_t i = 0; i < n; ++i) same = same && cfg_.get(changes[i].key) == changes[i].value;
  if (same) return {Result::Ignored, ""};
  size_t                 bad = 0;
  const config::SetError e   = cfg_.apply(changes, n, &bad);
  if (e != config::SetError::Ok) {
    std::snprintf(cfg_reason_, sizeof cfg_reason_, "%s: %s", config::wire(e),
                  config::info(changes[bad].key).name);
    return {Result::Rejected, cfg_reason_};
  }
  LOG_I(kTag, "config set keys=%u", static_cast<unsigned>(n));
  return {Result::Accepted, ""};
}

bool Controller::benchDataReset(Now now) {
  const config::ChannelCal none{};
  for (size_t ch = 0; ch < config::kCalChannels; ++ch) cfg_.setCalibration(ch, none);
  for (size_t i = 0; i < config::kProbeCals; ++i) cfg_.setProbeCal(i, config::ProbeCal{});
  LOG_W(kTag, "bench data reset");
  const bool learned = forgetFeatures(now);
  ilk_.forgetTest();  // written on the next tick
  return lamp_.forget(now) && learned;
}

void Controller::panelClear(Now now) { ilk_.panelClear(now); }
bool Controller::panelClearShown(uint32_t shown_seq, Now now) {
  if (alerts_.notifySeq() != shown_seq) return false;
  ilk_.panelClear(now);
  alerts_.ackAllInfo(alerts::AckSource::Panel, now, false);
  return true;
}
interlock::CmdResult Controller::panelLock(bool on) {
  const interlock::CmdResult r = ilk_.panelLock(on);
  saveModes(now_);
  return r;
}
void Controller::panelShutdown(Now now) {
  ilk_.panelShutdown(now);
  saveModes(now);
}
void Controller::panelEnable(Now now) {
  ilk_.panelEnable(now);
  saveModes(now);
}

uint32_t Controller::requestRestart(Now now) {
  restart_wanted_ = true;
  return ilk_.restartHoldLeft(now);
}

bool Controller::flush(Now now) {
  bool ok = lamp_.flush(now);
  ok      = flushFeatures(now) && ok;
  saveModes(now, true);
  saveLatches(now, true);
  ok = ok && !modesUnsaved() && !latches_.unsaved();
  if (ilk_.testRevision() != saved_test_rev_) ok = persistTest() && ok;
  return ok;
}

Snapshot Controller::snapshot(Now now) const {
  Snapshot s{};
  s.mono_s        = now.mono_s;
  s.unix_s        = now.unix_s;
  s.started       = started_;
  s.uv            = ilk_.uvView(now);
  s.valve         = ilk_.valveView(now);
  s.lamp          = lamp_.view(now);
  s.pump_on       = pumpOn();
  s.mains         = !(di_.valid & kDiMains) ? -1 : (di_.levels & kDiMains) ? 1 : 0;
  s.rollup        = alerts_.rollup();
  alerts_.rollupReason(s.rollup_reason, sizeof s.rollup_reason);
  s.notify_seq    = alerts_.notifySeq();
  s.alerts_shown  = static_cast<uint8_t>(alerts_.shownCount());
  s.to_clear      = static_cast<uint8_t>(alerts_.toClearCount());
  s.any_latch     = ilk_.anyLatch();
  s.system        = ilk_.systemView(now);
  s.control_mode  = cfg_.controlMode();
  s.buzzer        = cfg_.flag(config::Key::Buzzer);
  s.boot_reason   = boot_reason_;
  s.reset         = ResetView{cfg_.uvReset(), cfg_.valveReset(), uv_did_, valve_did_, reset_why_};
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    s.features[i] = cfg_.feature(static_cast<config::Feature>(i));
  }
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    s.spare_enabled[i] = cfg_.spareEnabled(static_cast<config::Spare>(i));
  }
  s.spare_relays  = spareRelays();
  s.restart_s     = restart_wanted_ ? static_cast<int32_t>(ilk_.restartHoldLeft(now)) : -1;
  s.di_levels     = di_.levels;
  s.di_valid      = di_.valid;
  viewFeatures(&s);
  return s;
}

}  // namespace aqualink::controller

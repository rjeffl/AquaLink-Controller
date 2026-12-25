// SPDX-License-Identifier: MIT
//
// The logic task's model: interlock, alerts, lamp and the glue between them and the board.
// Task FW-06. SAFETY-CRITICAL through the interlock it drives.
//
// ARDUINO-FREE: builds under env:native (FR-DX4), so the whole valve path, persistence and
// reboot included, is tested on the host. The FreeRTOS tasks (app/tasks.cpp) only move
// data in and out of it.
//
// - **Inputs.** Debounced DI levels from the `io` task, energized = 1. Until DI 1, DI 2
//   and DI 5 have each settled once after boot the interlock isn't ticked, and both relays
//   stay off, or as a warm reset left them if logic/warm_reset holds them (FR-A8). A held boot
//   that hasn't settled within warm::kValidateS turns them off. After that an input gone invalid (the bus lost for 1 s) reads as its safe
//   state: no 12 V, not ready, branch dead. So a bus outage past
//   `valve_fault_debounce_s` latches `valve_branch_fault`: with no inputs, nothing about
//   the valve can be trusted.
// - **Pump on/off** is DI 4, the Hawkeye H800 current switch, until the `pump` feature is `on` and
//   its module reads the CT (FR-WP2).
// - **Modes** persist in an NVS record, "modes", written whenever the interlock's
//   modesRevision() moves. Commands are rare, so it's written through. The panel lock (FR-A10) is
//   in it. A record that's there but can't be read starts off and unlocked, and raises
//   `config_reset`. So does one that's missing on a unit that has saved anything else: the first
//   boot writes it, so it was lost, or the flash couldn't be read, which looks the same. A failed
//   write is tried again at growing intervals, and at once with the next change, and raises
//   `save_failed` from the third in a row until one succeeds.
// - **Latches** are written by the interlock as they change. A write that failed, of a latch or of a
//   panel clear, is tried again here in the same way (FR-UV7). A retry only writes what's in force: it
//   can't set or clear a latch.
// - **No retry falls in an interlock test,** or in a tick where Relay 1 changes: the write would come
//   before the relay (FW-32). A new change is still written at once.
// - **The latest interlock test** (FR-UV9) persists in its own record, "iltest", written on the
//   tick after it ends, so that no flash write comes between the test and the relay.
// - **Alerts at boot:** `unexpected_reset` for a watchdog, panic or brownout reset (FR-A4),
//   and `config_reset` when the config store reports one (FR-C2).
// - **Spare relays and inputs** (FR-A9, FR-DI4) are in logic/spare_io. Nothing about them reaches
//   the interlock; they share its boot rules: nothing turns on before validation.
// - **Pressure** (FW-12) is in sensors/analog and sensors/pressure. It runs while the `pressure`
//   feature measures, before the interlock's inputs have settled too, and its results go only
//   to the snapshot and the alerts.
// - **The other feature modules** (FW-33) run the same way: comms/droplet, sensors/pump,
//   sensors/temperature, sensors/power, logic/leaks and storage/capture. Each has its own small
//   function below, so tasks that build them don't edit the same lines. sensors/analog runs while
//   any of `pressure`, `pump` and `temperature` measures.
// - **Except the mains-loss decision** (FR-PW4, FW-15): sensors/power's reaches the interlock through
//   mainsTick() and requestMainsLoss(), and only with `mains` at `on`. SAFETY-CRITICAL.
// - **No method here clears a latch except panelClear() and panelClearShown()**, which the ui
//   task's confirmed clear calls (FR-UI3). Commands pass straight to the interlock, which refuses.

#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "clock/clock.h"
#include "config/config.h"
#include "comms/droplet.h"
#include "logic/alerts.h"
#include "logic/commission.h"
#include "logic/interlock.h"
#include "logic/lamp.h"
#include "logic/leaks.h"
#include "logic/spare_io.h"
#include "logic/warm_reset.h"
#include "sensors/analog.h"
#include "sensors/power.h"
#include "sensors/pressure.h"
#include "sensors/pump.h"
#include "sensors/temperature.h"
#include "storage/capture.h"
#include "storage/nvs_store.h"

namespace aqualink::controller {

using clock::Now;

// DI positions in the raw and debounced bytes (PRD §6.5). Bit n is IN(n+1).
inline constexpr uint8_t kDiV12      = 1u << 0;  // DI 1: 12 V at the valve
inline constexpr uint8_t kDiNotReady = 1u << 1;  // DI 2: Viqua NC closed = not ready
inline constexpr uint8_t kDiMains    = 1u << 2;  // DI 3: mains present
inline constexpr uint8_t kDiPump     = 1u << 3;  // DI 4: Hawkeye H800, pump current
inline constexpr uint8_t kDiBranch   = 1u << 4;  // DI 5: valve branch live
inline constexpr uint8_t kDiInterlock = kDiV12 | kDiNotReady | kDiBranch;

enum class BootReason : uint8_t { PowerOn, Watchdog, Panic, Brownout, Software, Other };
const char* wire(BootReason r);  // contract §3.1 `device.boot_reason`

struct DiFrame {
  uint8_t levels;  // debounced, energized = 1
  uint8_t valid;   // settled inputs
};

// Everything the `io` task drives. The spares can't name K1 or the AC relay (logic/spare_io.h).
struct Drive {
  interlock::Outputs safety{false, false};
  uint8_t            spares = 0;  // spare::kRelayBits
};

// FR-A8, contract §3.1 `reset`: the two settings, and what the last boot did.
struct ResetView {
  config::UvReset    uv_reset;
  config::ValveReset valve_reset;
  warm::UvDid        uv;
  warm::ValveDid     valve;
  warm::Reason       reason;
};

// What the ui and comms tasks read, copied out once per logic tick.
struct Snapshot {
  uint32_t              mono_s;
  int64_t               unix_s;
  bool                  started;      // the interlock has had its first valid inputs
  interlock::UvView     uv;
  interlock::ValveView  valve;
  lamp::View            lamp;
  int8_t                pump_on;        // 1, 0, or -1 for null (sensors/pump.h has the source)
  int8_t                mains;          // 1, 0, or -1 (DI 3 invalid)
  alerts::Rollup        rollup;
  char                  rollup_reason[96];
  uint32_t              notify_seq;
  uint8_t               alerts_shown;   // listed, without the log-only ones
  uint8_t               to_clear;       // of those, what a panel clear would act on (FR-UI3)
  bool                  any_latch;
  interlock::SystemView system;         // contract §3.13
  config::ControlMode   control_mode;
  bool                  buzzer;       // the `buzzer` setting, for the panel (FR-UI2)
  BootReason            boot_reason;
  ResetView             reset;
  config::FeatureMode   features[config::kFeatureCount];  // FR-C8
  bool                  spare_enabled[config::kSpareCount];  // FR-A9, FR-DI4
  uint8_t               spare_relays;  // K2-K4 that are on, as spare::kRelayBits
  int32_t               restart_s;    // until a requested restart; -1 for none
  uint8_t               di_levels;
  uint8_t               di_valid;
  pressure::View        pressure;     // all zero while the `pressure` feature is off
  // Each reads unknown while its feature is off.
  droplet::View         droplet;
  pump::View            pump;
  temperature::View     temperature;
  power::View           power;
  leaks::View           leaks;
  capture::View         capture;
};
// The tasks pass it through FreeRTOS queues, which copy bytes.
static_assert(std::is_trivially_copyable<Snapshot>::value, "Snapshot goes through queues");

// `reset_baseline`'s target (contract §4.4).
enum class Baseline : uint8_t { PumpStart, PumpCurrent, AwayDecay, DpOffset, Count };
const char* wire(Baseline b);  // "pump_start" | "pump_current" | "away_decay" | "dp_offset"

class Controller {
 public:
  static constexpr const char* kModesKey = "modes";
  static constexpr const char* kTestKey  = "iltest";

  Controller(config::Config& cfg, storage::Backend& backend, alerts::AlertRegistry& alerts);

  // Boot: loads the latches (through the interlock), the persisted modes and the lamp
  // record, and raises the boot alerts. Both relays off, except one that `boot` holds (FR-A8).
  void begin(BootReason reason, const storage::LoadReport& cfg_report, Now now,
             const warm::Boot& boot = warm::Boot{});

  // One logic tick with the latest debounced inputs.
  void tick(const DiFrame& di, Now now);

  // The feature modules, after tick(): every Waveshare frame in order, then one featureTick() with
  // the same millisecond clock. A module whose feature is off isn't called.
  void analogFrame(const analog::Frame& f);
  void featureTick(uint32_t t_ms, Now now);
  // Droplet's messages, before featureTick(). `link` numbers the subscription in force.
  void dropletLink(uint32_t link) { droplet_.link(link); }
  void dropletMessage(const droplet::Message& m, Now now);
  // The LM75 and the INA226 (FR-PW7), before featureTick(), with its clock.
  void boardReading(const power::Board& b, uint32_t t_ms);
  // Effective home/away (FR-HA2), before featureTick(). Only logic/leaks reads it.
  void setAway(bool away) { away_ = away; }

  interlock::Outputs outputs() const;
  // The same with K2-K4.
  Drive              drive() const { return Drive{outputs(), spareRelays()}; }

  // --- commands (contract §4.1, §4.2, §4.2b, §4.4). None clears a latch. Source::Panel is for
  // the ui task only, after its confirm guard: the panel lock doesn't apply to it (FR-A10). ---
  interlock::CmdResult uvCommand(interlock::UvCmd cmd, Now now,
                                 interlock::Source src = interlock::Source::Remote);
  interlock::CmdResult valveCommand(interlock::ValveCmd cmd, Now now,
                                    interlock::Source src = interlock::Source::Remote);
  interlock::CmdResult systemCommand(interlock::SystemCmd cmd, Now now,
                                     interlock::Source src = interlock::Source::Remote);
  // An operating setting (§4.6a). Moves no relay, except a spare that's on and gets disabled.
  interlock::CmdResult settingCommand(const config::SettingChange& c, Now now);
  interlock::CmdResult spareCommand(config::Spare relay, bool on);  // §4.2a
  bool                 lampReplaced(Now now);
  // Contract §4.4, §4.5. The hydrant toggle is `rejected` with `disabled` while `droplet` is off.
  // filterReplaced() clears the ΔP offset's history, so the next auto-zero starts it afresh (FR-P7).
  interlock::CmdResult hydrantCommand(bool on, Now now);
  interlock::CmdResult filterReplaced(Now now);
  interlock::CmdResult resetBaseline(Baseline b, Now now);
  // FR-DX3, FR-C4, from the console only. A capture is refused with `disabled`, `busy` or `full`.
  interlock::CmdResult captureStart(uint32_t window_s, Now now);
  bool                 captureStop() { return capture_.end(capture::End::Stopped); }
  capture::View        captureView() const { return capture_.view(); }
  capture::Pipe&       capturePipe() { return capture_.pipe(); }  // for the store task
  // Records a hook's figure afresh: `pump` and `decay` forget their baselines, and learn them again as they
  // always do. `disabled` while the feature it needs is off.
  interlock::CmdResult commissionStart(commission::Hook h, Now now);
  // Line `i` of what a hook has recorded. False past the last.
  bool                 commissionShow(commission::Hook h, size_t i, char* out, size_t cap) const;
  alerts::AckResult    ack(alerts::AlertId id, alerts::AckSource src, Now now);
  size_t               ackAllInfo(alerts::AckSource src, Now now);
  // Operating settings: `cmd/setting` and the console (FR-C1, contract §4.6a).
  void                 setControlMode(config::ControlMode m);
  // FR-A8, the same rule. No relay moves: the next reset uses it.
  void                 setUvReset(config::UvReset v) { cfg_.setUvReset(v); }
  void                 setValveReset(config::ValveReset v) { cfg_.setValveReset(v); }

  // FR-C8, the same rule (contract §4.0a, §5.1). The alerts follow at once, and a feature
  // going off forgets its readings.
  void                 setFeature(config::Feature f, config::FeatureMode m, Now now);
  bool                 setAlertNotify(alerts::AlertId id, config::AlertNotify n, Now now);
  // FR-A9, FR-DI4, the same rule. Disabling a relay that's on turns it off.
  void                 setSpareEnabled(config::Spare s, bool on);
  // FR-PW4: the power module's mains-loss decision, from mainsTick(). features::mains_loss_hold()
  // lets it reach the interlock only with `mains` at `on`.
  void                 requestMainsLoss(bool lost) { mains_loss_request_ = lost; }

  // `cmd/config` (contract §4.6): all the changes or none. Rejected with `out_of_range` and the
  // key at fault, or `ignored` if every value is already in force.
  interlock::CmdResult configCommand(const config::Change* changes, size_t n);

  // FR-C9: clears what the unit learned or counted on the bench: pressure calibration,
  // the auto-zero history, the latest interlock test, and the lamp's hours, starts and date.
  // Settings, modes, the panel lock and latches stay, and no relay moves. A task
  // that adds learned or counted data clears it here. False if a write failed.
  bool                 benchDataReset(Now now);

  // --- panel, after the ui task's confirm guard (FR-UI3, FR-UI4) ---
  void panelClear(Now now);
  // Button C (FR-UI3): clears the latches and acknowledges the other alerts that notify. False,
  // and nothing changes, if an alert has come in since `shown_seq`, so the screen that was
  // confirmed didn't name it.
  bool panelClearShown(uint32_t shown_seq, Now now);
  // FR-A10. Saved at once. Moves no relay.
  interlock::CmdResult panelLock(bool on);
  void panelShutdown(Now now);
  void panelEnable(Now now);

  // A console reboot or an OTA restart (FR-V10): it waits until the valve's minimum open time
  // has passed, and for an interlock test to end. restartDue() is true once it may happen; the caller then restarts. Returns the
  // seconds to wait. A request can't be cancelled, and asking again changes nothing.
  uint32_t requestRestart(Now now);
  bool     restartDue(Now now) const { return restart_wanted_ && ilk_.restartHoldLeft(now) == 0; }

  // FR-A8. True once the interlock has run, or a held boot has been given up: the record of
  // this boot's state replaces the one saved at its start, and the backstop timer stops.
  bool         validated() const { return started_ || !holding_; }
  // Whether warmRecord() should replace the saved one: once validated, or once a command has
  // changed a mode or the lock before that, which flash may not have, or the panel has cleared a
  // latch, which the saved record would bring back.
  bool         warmRecordDue() const {
    return validated() || ilk_.modesRevision() != begin_modes_rev_ ||
           ilk_.latchMask() != begin_latches_;
  }
  warm::Record warmRecord(Now now) const;

  // Before an OTA reboot: commits what's pending, latches included.
  bool flush(Now now);

  Snapshot snapshot(Now now) const;

  const interlock::Interlock& interlock() const { return ilk_; }
  uint32_t modesWrites() const { return modes_writes_; }
  // The modes or the lock differ from what flash has.
  bool     modesUnsaved() const {
    return modes_dirty_ || ilk_.modesRevision() != saved_modes_rev_;
  }

  // A latch or a panel clear that flash may not have.
  bool     latchesUnsaved() const { return latches_.unsaved(); }

 private:
  interlock::Inputs mapInputs(const DiFrame& di) const;
  // A write that failed, and when to try it again.
  struct Retry {
    uint8_t  fails = 0;  // in a row
    uint32_t at    = 0;  // mono_s
    bool     wait(uint32_t mono_s) const {
      return fails != 0 && static_cast<int32_t>(mono_s - at) < 0;
    }
    void failed(uint32_t mono_s);
  };
  void              saveModes(Now now, bool at_once = false);
  bool              persistModes(Now now);
  void              saveLatches(Now now, bool at_once = false);
  bool              retryAllowed() const;
  void              updateSaveAlert(Now now);
  bool              anyOtherRecord() const;
  void              loadTest();
  bool              persistTest();
  interlock::PersistedModes loadModes(bool* unreadable);
  void              followReopen();
  uint8_t           spareRelays() const;
  int8_t            pumpOn() const;  // Snapshot::pump_on
  int8_t            pumpDi4() const;
  bool              measures(config::Feature f) const;
  bool              analogMeasures() const;
  bool              railWatched() const;
  bool              leaksMeasure() const;
  // One per feature module, in featureTick()'s order.
  void              dropletTick(uint32_t t_ms, Now now);
  void              pumpTick(uint32_t t_ms, Now now);
  void              pressureTick(Now now);
  void              temperatureTick(uint32_t t_ms, Now now);
  void              mainsTick(uint32_t t_ms, Now now);
  void              leaksTick(uint32_t t_ms, Now now);
  void              captureTick(uint32_t t_ms, Now now);
  void              drawdownTick(uint32_t t_ms);
  bool              hookMeasures(commission::Hook h) const;
  void              stopFeature(config::Feature f, Now now);
  bool              forgetFeatures(Now now);  // FR-C9
  bool              flushFeatures(Now now);
  void              viewFeatures(Snapshot* s) const;

  config::Config&        cfg_;
  storage::Backend&      be_;
  alerts::AlertRegistry& alerts_;
  storage::LatchStore    latches_;
  interlock::Interlock   ilk_;
  lamp::Lamp             lamp_;
  spare::Relays          spares_;
  analog::FrontEnd       analog_;
  pressure::Pipeline     pressure_;
  droplet::Monitor       droplet_;
  pump::Monitor          pump_;
  temperature::Monitor   temperature_;
  power::Monitor         power_;
  leaks::Monitor         leaks_;
  capture::Recorder      capture_;
  commission::Drawdown   drawdown_;

  BootReason boot_reason_  = BootReason::PowerOn;
  bool       started_      = false;
  bool       restart_wanted_ = false;
  uint8_t    held_spares_  = 0;      // at boot
  bool       holding_      = false;  // a relay is held and the interlock hasn't run yet
  warm::UvDid    uv_did_     = warm::UvDid::Off;
  warm::ValveDid valve_did_  = warm::ValveDid::Closed;
  warm::Reason   reset_why_  = warm::Reason::ColdBoot;
  uint32_t       crash_age_s_[warm::kPriorCrashes] = {warm::kNoCrash, warm::kNoCrash};  // at boot
  bool       mains_loss_request_ = false;
  bool       away_         = false;
  char       cfg_reason_[48]     = {};
  DiFrame    di_{0, 0};
  Now        now_{0, 0};  // the last tick's, for what the panel changes between two
  uint32_t   begin_modes_rev_ = 0;
  uint8_t    begin_latches_   = 0;      // Interlock::latchMask() after begin()
  bool       driven_valve_    = false;  // Relay 1 as the last tick left it
  uint32_t   saved_modes_rev_ = 0;
  uint32_t   tried_modes_rev_ = 0;
  bool       modes_dirty_     = false;  // flash doesn't have what begin() started with
  Retry      modes_retry_;
  Retry      test_retry_;
  Retry      latch_retry_;
  uint32_t   seen_latch_fails_ = 0;     // LatchStore::writeFailures() already counted
  const char* save_alert_     = nullptr;  // the `save_failed` reason in force
  uint32_t   modes_writes_    = 0;
  uint32_t   saved_test_rev_  = 0;
};

}  // namespace aqualink::controller

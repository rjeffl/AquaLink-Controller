// SPDX-License-Identifier: MIT
//
// Unmetered draw, hydrant toggle, passive decay and the away decay test (FR-D1 to FR-D5; contract
// §3.7).
//
// Task FW-16, in FW-33's slot.
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// logic/controller calls it, from the logic task under its mutex, while `droplet` or `pressure`
// measures: tick() each logic tick, last of the feature modules, so its inputs are this tick's.
// featureOff() when any feature goes off, stop() when both are, forget() for the bench data reset
// (FR-C9), flush() before a planned restart.
//
// **Inputs, frozen by FW-33.** Each is unknown while its feature is off or its source has failed.
// Unknown must never count as "no flow", "pump off" or "steady pressure":
// - **Flow**: `droplet.fresh == 1`, then `droplet.flow_gpm`, exactly 0 below the deadband
//   (comms/droplet.h). Not fresh: `unmetered_draw` is unknown, not true and not false (FR-D1).
// - **Pump**: `pump_on` 1, 0 or -1. It's already the right source, DI 4 or the CT (sensors/pump.h).
// - **Pressure**: `pressure.p[0].valid`, then `mean` and `slope`. `slope` is NaN until half of
//   `p_window_s` has been seen after a gap. A rail, Modbus or sensor fault clears `valid` at once or
//   within a second, and the view doesn't say how old a reading is: `valid` is the freshness test.
//   With `pressure` off, `valid` is false.
// - **Valve**: `valve_powered` is Relay 1 on with 12 V seen: it has no position feedback (contract §3.3).
//
// **A "no flow" says nothing about the time since its message**, up to 45 s ago. So a draw is
// confirmed, and a pressure compared, only when a Droplet message arrives: it covers the time since
// the one before.
//
// - **Unmetered draw** (FR-D1): the pump on and no flow for `unmetered_debounce_s`, and then a message
//   that still says no flow. Until then it's false. An unknown spell makes the state unknown. If it
//   lasts kGapS or less, the draw goes on after it with that time left out; otherwise it's a new one.
// - **Escalation** (FR-D3): `unmetered_alert_s` of draw outside the hydrant toggle, or
//   `unmetered_quiet_s` of it in the quiet window, or any draw while away. One timer does for both: it leaves
//   out unknown spells, and a draw that began before the window counts from its start. The alert lasts until the draw is known to have ended or the toggle is
//   set. With the wall clock unknown there's no quiet window. The pump topping up the tank after
//   someone has used water is an unmetered draw too.
// - **Hydrant toggle** (FR-D2): in RAM, so a restart ends it. Unknown while `droplet` is off.
// - **Passive decay** (FR-D4): home, valve open, pump off and no flow. P1 is compared over
//   kDecaySpanS, or sooner once it has fallen kDecayDropPsi, and the rate stands until the next span.
//   A rate above `decay_rate_psi_min` alerts, and one that isn't ends it.
// - **Away test** (FR-D5): one per shutdown. It starts kSettleS after the system is off, the pump is off
//   and P1 reads, if the house is away then. It doesn't need `away` after that, so HA going offline
//   doesn't end it. It's done after kTestMaxS, or when P1 is below kFloorPsi, where the tank is empty
//   and the rate would only fall. The pump running, the system coming on, or P1 being unknown for more
//   than kGapS or moving kGapStepPsi over a shorter gap cuts it short. Unless the system is on, another
//   can start.
//   - **It counts** once it has run kTestMinS or P1 has fallen kTestDropPsi. Until then the result
//     before it stands. The result is refreshed every kStepS.
//   - **The baseline** is the rate of the first test of kTestMinS or more after a reset, taken when it
//     ends, unless the tank ran empty: that's a leak, not a baseline. A later one is exceeded once P1 has fallen kMarginPsi further than the baseline rate
//     explains. The margin covers noise and the tank's temperature.
// - **A restart** ends the test, the toggle and the draw's timer. The test's result is kept as of the last
//   write, sets no baseline, and another test starts if the system is still off. That one replaces the
//   result once it counts, even if it's shorter.
// - **Flash.** One record, with the baseline and the latest result, written at most every
//   kCommitIntervalS, and at once when the baseline is set or reset. A failed write waits for the next.
//   A record that can't be read isn't overwritten, and no baseline is learned until it has been. A
//   corrupt one is dropped.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "comms/droplet.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "sensors/pressure.h"
#include "storage/nvs_store.h"

namespace aqualink::leaks {

// FR-D5, the latest away test.
struct AwayTest {
  bool    have             = false;
  int64_t start_unix_s     = 0;  // 0: wall clock unknown
  int32_t dur_s            = -1;
  float   drop_psi         = NAN;
  float   rate_psi_min     = NAN;
  float   baseline_psi_min = NAN;  // NaN: none yet
  int8_t  exceeded         = -1;   // 1, 0, or -1 without a baseline
};

struct View {
  int8_t   unmetered_draw    = -1;  // 1, 0, or -1 unknown
  int32_t  unmetered_draw_s  = -1;
  int8_t   hydrant           = -1;  // 1, 0, or -1 unknown
  int32_t  hydrant_expires_s = -1;
  float    decay_psi_min     = NAN;
  AwayTest away{};
};

struct Inputs {
  uint32_t       t_ms = 0;
  droplet::View  droplet{};
  int8_t         pump_on = -1;
  pressure::View pressure{};
  bool           valve_powered = false;
  bool           away       = false;  // effective (FR-HA2): anything unsure is home
  bool           system_off = false;  // commanded off, with Relay 1 and UV power off
};

// The PRD's quiet window (§5.10), local time.
inline constexpr uint32_t kQuietFromS   = 1 * 3600;
inline constexpr uint32_t kQuietToS     = 6 * 3600;
inline constexpr uint32_t kGapS         = 300;    // a broker reconnect takes a minute or two
inline constexpr uint32_t kDecaySettleS = 30;     // after the pump stops; or p_window_s if longer
inline constexpr uint32_t kDecaySpanS   = 300;
inline constexpr float    kDecayDropPsi = 2.0f;
inline constexpr uint32_t kSettleS      = 300;
inline constexpr uint32_t kTestMinS     = 1800;
inline constexpr uint32_t kTestMaxS     = 86400;  // a whole day, so night and day even out
inline constexpr uint32_t kStepS        = 300;
inline constexpr float    kTestDropPsi  = 5.0f;
inline constexpr float    kMarginPsi    = 2.0f;
inline constexpr float    kFloorPsi     = 10.0f;
inline constexpr float    kGapStepPsi   = 1.0f;   // P1 moved by this over a gap: the pump ran, or a new calibration

class Monitor {
 public:
  static constexpr const char* kKey             = "leaks";
  static constexpr uint32_t    kCommitIntervalS = 3600;  // flash wear, as for the lamp record
  static constexpr uint32_t    kReadRetryS      = 60;

  Monitor(const config::Config& cfg, storage::Backend& be, alerts::AlertSink& alerts)
      : cfg_(cfg), be_(be), alerts_(alerts) {}

  void begin(clock::Now now);
  void tick(const Inputs& in, clock::Now now);
  // A feature has just gone off, and the configuration says so: ends what needed it.
  void featureOff(clock::Now now);
  // Both have: resolves the alerts, saves the result and forgets the rest.
  void stop(clock::Now now);
  bool forget(clock::Now now);  // FR-C9. The write's result
  bool flush(clock::Now now);   // true if nothing was pending or the write succeeded
  // FR-D2, contract §4.5. `on` while set restarts the timer. False: `droplet` is off.
  bool hydrant(bool on, clock::Now now);
  bool hydrantOn() const { return hydrant_; }
  // `reset_baseline` (contract §4.4): learn it again. Persisted at once; the write's result.
  bool     resetBaseline(clock::Now now);
  View     view() const;
  uint32_t commits() const { return commits_; }

 private:
  enum class Test : uint8_t { Idle, Settling, Running, Done };

  bool measures(config::Feature f) const;
  void alert(alerts::AlertId id, bool* raised, bool want, const char* reason, clock::Now now);
  void tickHydrant(clock::Now now);
  void tickDraw(const Inputs& in, bool message, uint32_t dt, clock::Now now);
  void tickDecay(const Inputs& in, bool message, clock::Now now);
  void tickTest(const Inputs& in, clock::Now now);
  void dropDraw();
  void dropDecay();
  bool counts() const;
  void report(clock::Now now);
  void endTest(clock::Now now, Test next);
  bool load();
  bool commit(clock::Now now);

  const config::Config& cfg_;
  storage::Backend&     be_;
  alerts::AlertSink&    alerts_;
  View                  view_{};  // `away` is the stored result
  // All times are mono_s, which doesn't wrap.
  bool     started_ = false;
  uint32_t last_s_  = 0;
  uint32_t seq_     = 0;  // droplet.interval's

  bool     hydrant_ = false;
  uint32_t hydrant_until_ = 0;

  bool     pending_ = false, draw_ = false, draw_gap_ = false, escalated_ = false;
  uint32_t pending_since_ = 0, draw_gap_since_ = 0;
  uint32_t draw_s_ = 0, unexpected_s_ = 0;

  bool     quiet_ = false, anchored_ = false, decaying_ = false;
  uint32_t quiet_since_ = 0, anchor_s_ = 0;
  float    anchor_psi_ = 0;

  Test     test_ = Test::Idle;
  bool     test_gap_ = false, exceeded_ = false;
  uint32_t settle_since_ = 0, test_start_ = 0, test_gap_since_ = 0, step_s_ = 0;
  uint32_t test_dur_ = 0;  // to the last known reading
  int64_t  test_unix_ = 0;
  float    test_psi_ = 0, test_last_psi_ = 0;

  bool     draw_alert_ = false, decay_alert_ = false, away_alert_ = false;

  float    baseline_ = NAN;  // psi/min. Persisted, with view_.away
  bool     unread_ = false;  // flash has a record that couldn't be read
  bool     drop_baseline_ = false;  // reset since: don't take the record's
  bool     dirty_ = false, urgent_ = false;
  uint32_t last_commit_s_ = 0, last_read_s_ = 0, commits_ = 0;
};

// Line `i` of `leaks show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::leaks

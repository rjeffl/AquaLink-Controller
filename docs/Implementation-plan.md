# AquaLink — Implementation plan

**Date:** 2026-12-06
**Implements:** [PRD v0.34](./AquaLink-PRD.md)
**Status:** Active. Tick each task's checkbox when it's done

This plan breaks the PRD into tasks that each fit one working session. A session ends in
one branch and one PR, or for bench and deployment work, one recorded result. Requirement
IDs (FR-…, RISK-…, Q…) refer to the PRD.

## 1. Priorities and constraints

**The valve is the critical path.** The motorized valve, with the Viqua contact in series,
is the only fail-safe between a failed UV lamp or controller and the house. The manual gate
valves in series don't act on their own. Pressure, pump, and flow data are information only.
So the first goal is AquaLink driving the valve and the Viqua reliably, and everything else
follows once that's stable.

**All the firmware is built and soaked before cutover (2026-12-20, D34).** The old controllers
have to come out to make room for the enclosure, so every connection through Phase 2 is made on
the day of cutover. The firmware for those connections is therefore finished first, tested on the
bench as one image (BN-09) and soaked as that image (BN-05). Phases 1A, 1B and 2 then activate
features that are already installed, through the settings in FW-25. Valve and UV still go live
first, alone, and prove stable before anything else is activated.

**The existing system keeps running until AquaLink replaces each part.** Today two Z-Wave
I/O devices and a Z-Wave switch, run from Indigo, do this job. They retire in stages:

| Stage | AquaLink takes over | Retired |
|---|---|---|
| Phase 1A | Viqua AC power, valve relay, valve and UV sensing, latched faults, panel clear, pump on/off from the Hawkeye H800 on DI 4. P1, P2, the pump CT and mains sense are all wired, with their features in `observe` | Zen17, Z-Wave switch, Mimo2+ and its 5 V supply, and every Indigo script for this subsystem |
| Phase 1B | P1, P2, low-pressure warning. Calibration and activation only; no rewiring | — |
| Phase 2 | Pump current, mains sense, Droplet analytics. Thresholds and activation only | Hawkeye H800, after cross-checking against the CT |

The Zen17 and the Mimo2+ come out together at Phase 1A, which frees the space for the new
enclosure. **Between Phase 1A and 1B there's no low-pressure alert.** That's accepted: the
pressure data only drives that alert today. Pressures do show in HA from cutover, uncalibrated.

**What's on hand and where it is.**

- Every component is in hand. The 1 A slow-blow fuse is fitted (Jeff, 2026-12-28).
- The legacy pump current switch is a Hawkeye H800 wired to the Zen17. The Mimo2+ carries
  only the two pressure signals.
- The panel is built and running on the bench (BN-01, `docs/bench/README.md`).
- **Once mounted, the StamPLC has no SD access, but USB stays reachable** in the production
  enclosure (confirmed 2026-12-20). Updates go over the air (FW-19), the console is TCP on the
  LAN, and logs and captures are in internal flash, read over WiFi. USB is the fallback for all
  of them when WiFi is down (D35).
- **Installed and staying in place:** both MIPAN transducers (sampled today by the Mimo2+),
  the U.S. Solid valve (2 years in service), the Viqua D4+, and the Droplet (running in HA).
- **Pressure is verified on the bench with the spare MIPAN** (BN-06), including the loading
  and rail noise tests (§6.2 steps 4 and 6), before the installed transducers are rewired.
- **The valve can't be bench-tested.** The bench checks its wiring and interlock with no load. Valve inrush is measured
  on the existing installation, which doesn't disturb it.

## 2. How to use this plan

- **Task IDs** are stable. Name branches and PRs after them, such as `fw-03-interlock`.
- **Each task lists** what it depends on, what it covers, and what "done" means. A session
  starts by reading the task and the PRD sections it names.
- **Pure logic comes first.** Firmware is written as Arduino-free modules under
  `env:native` (FR-DX4) where possible, so it's tested before it reaches hardware.
- **Bench results feed back into the PRD** through DOC-01.
- **Status** is tracked by ticking the checkbox in each task's heading.

### Workstreams

| Prefix | Workstream | Where the work lands |
|---|---|---|
| IF | Interface contracts | `docs/` in this repo |
| FW | Firmware | `firmware/` in this repo |
| BN | Bench build and verification | Results in `docs/bench/` |
| HA | Home Assistant | `mc-home-assistant`: `packages/mc_aqualink_package.yaml`, pyscript |
| DP | Site work: records, install, cutover, commissioning | Records in `docs/commissioning/` |
| DOC | PRD maintenance | `docs/AquaLink-PRD.md` |

**HA work rule.** Edits to the HA share follow `mc-home-assistant`'s rule: run
`scripts/sync-from-ha.sh` and commit before editing files on `/Volumes/config`. The
`ha-prod` MCP server is available for reading state and history.

## 3. Critical path

```
Done: FW-01–17, 19, 21–28, 30–35 · BN-01–04, 06–09 · HA-01–04, 09, 10

Full build (before cutover)
  FW-25 activation ─► FW-26 spare I/O ───────────────────────────────┐
                  ├─► FW-09 ─► FW-12 ─┬─► FW-14 ─┐                   │
                  ├─► FW-13 ──────────┼──────────┼─► FW-16 ─► FW-17 ─┐
                  └─► FW-15 ──────────┼──────────┼───────────────────┤
                                      └─► FW-24 ─┴───────────────────┤
  FW-33 foundation comes before FW-13, FW-14, FW-15, FW-16, FW-17 and FW-24
  FW-27 system control, interlock test ─► FW-28 panel screens ───────┤
                                                                     ▼
                   HA-02, HA-03, HA-10 ◄───────────── BN-09 full-build bench test
                                   │                                 ▼
                                   │                  HA-09 bench activity driver
                                   │                                 ▼
                                   │                  BN-05 release soak, one frozen image
  DP-01 as-is record, rollback ────┴───────────────────────────────► ▼
                                                      DP-02 cutover: all wiring, valve and UV on

Activation (no new firmware planned)
  DP-03 stabilize ─► DP-04 pressure on ─► DP-05 pump, mains, Droplet on ─► DP-06 commissioning
  DP-08 temperature probes, whenever they're in hand after DP-04
  Phase 3 — alerting from tuned analytics
```

**Build order:** FW-25, FW-26, FW-09, FW-12, FW-33, FW-13, FW-14, FW-15, FW-16, FW-24, FW-17. FW-25 goes
first because every later task registers its feature with it. FW-33 makes the shared edits of the six tasks after it, once. FW-27 and then FW-28 fit
anywhere before BN-09. FW-29, the console app, gates nothing. FW-30, the panel lock, also comes before BN-09,
and so do FW-31, the retry of a fault latch that couldn't be saved, and FW-32, the fixes from its review.
FW-34, the MQTT drops, goes in before BN-09 if Jeff agrees.
FW-35, the panel's temperature page, also comes before BN-09, because no firmware is planned after it.

**MQTT contract:** FW-25 starts with the next contract revision, for the feature settings, the
memory fields and FW-26's spare I/O, before any code. Later tasks build to it and revise it only
if they must.

**FW-15, FW-26, FW-27, FW-30, FW-31 and FW-32 are the only firmware tasks after FW-25 on the safety path.** FW-15 can close the
valve and cut UV. FW-26 shares the valve relay's register and changes the warm-reset code.
FW-27 changes when the valve relay opens on a planned UV-off. FW-30 changes who may turn UV and the valve on. FW-31 changes
how the safety latches are saved, and FW-32 how they're read at boot. All get the same review as FW-03.

### What can run in parallel

- After FW-25: FW-26, FW-09, FW-13 and FW-15 are separate modules.
- After FW-33: FW-13, FW-14 and FW-24, each in its own module. Then FW-15 and FW-16, then FW-17.
- DP-01 (site records) needs no firmware. It's still open and gates DP-02.
- HA-02 and HA-03 need the bench unit, so test them before it moves to the wall. HA-08 is optional and can wait until
  after cutover.

---

## 4. Phase 0 — Foundation

### [ ] BN-00 Remaining parts

- **Depends on:** nothing
- **Covers:** Q2, D23, FR-C3
- **In hand:** the CCT40-203, which is solid-core, and the spare MIPAN. Threading the pump
  conductor through the CT is planned for DP-02.
- **Work:** Check the CCT40-203's response time on Dwyer's own datasheet. Confirm a reference pressure gauge is available, and
  optionally a hand pump or air line with a gauge, so the spare MIPAN can be checked under
  pressure on the bench.
- **Done when:** the response time is recorded and a reference gauge is available.

### [x] IF-02 Service access with the panel mounted

- **Depends on:** nothing. **Blocks BN-01:** decide before the panel is assembled
- **Covers:** D11, D12, D29, FR-A2, FR-C5, FR-DX3, the serial console
- **Work:** Decide, and record in the PRD:
  - **SD card or none (D29).** With a card: an industrial-grade card installed for good;
    logs and captures read only over WiFi (HTTP or MQTT); full and worn-out cards handled
    in firmware, and a card failure reported as an alert, never a stop. Without one: where
    FR-A2's outage buffer and FR-DX3's captures go instead (internal flash, or a smaller
    RAM buffer), and how D12 changes.
  - **Firmware updates without USB (D11, FR-C5).** OTA becomes required before DP-02, with
    a rollback partition so a bad image boots back to the last good one, and an
    authenticated upload.
  - **Serial-console functions without USB.** `control_mode` (contract §4.0), calibration
    constants (FR-C3) and the device ID move to the panel, or to a local, authenticated
    network path that HA can't drive. Nothing that relaxes safety goes over MQTT.
  - **Recovery if OTA and WiFi both fail:** what has to come off the wall, and whether a
    reachable USB extension or service port is worth adding to the enclosure.
- **Done when:** D11, D12 and D29 are closed in the PRD, and BN-01, FW-11 and FW-17 name
  the choice.
- **Result (2026-12-07, PRD v0.10):** no SD card (D29). The event and log rings and
  captures use the flash `storage` partition, read over WiFi; HA keeps history (D12). OTA is
  required, authenticated, signature-checked, with rollback, and never automatic (D11,
  FR-C5): new task FW-19. The serial console's functions move to a password-protected TCP
  console, with a panel-enabled BLE console as the fallback when WiFi is down (FR-DX6): FW-19
  and new task FW-20. Neither console clears a safety latch. USB through a low-profile
  adapter is the last resort. **Revised 2026-12-20 (D35):** USB proved reachable in the
  enclosure, so the BLE console and FW-20 are dropped.

### [x] IF-01 MQTT and module interface contract

- **Depends on:** nothing
- **Covers:** §8.1, §8.2, FR-M1 to FR-M4, FR-D6, FR-D7
- **Work:** Write `docs/mqtt-contract.md`: every topic, its JSON fields, units, retain flag,
  and cadence; command payloads and their validation ranges; the Discovery entity list.
  Define the alert record (ID, severity, latched, safety or informational, timestamp,
  reason) once. **Mark which topics and entities Phase 1A needs** (`status`, `state/uv`,
  `state/valve`, `state/health`, `cmd/uv`, `cmd/valve`, `cmd/away`), so FW-07 and HA-01 can
  ship that subset first.
- **Done when:** the contract covers every topic in §8.1 and marks the Phase 1A subset.
- **Result:** [`mqtt-contract.md`](./mqtt-contract.md). Phase 1A also takes `state/pump`
  (`running` from DI 4), `cmd/service` (`ack`, `ack_info_alerts`, `lamp_replaced`) and
  `event/command`. The alert interface for FW-03 and FW-04 is sketched in contract §5.5.
  Revision 3 (2026-12-07) accepts the contract: espMqttClient, a broker user with an ACL,
  and frozen config ranges (D30).

### [x] FW-01 Repo scaffold and GateLink board layer

- **Depends on:** nothing
- **Covers:** §4.5, §7.1, FR-DX4, FR-DX5
- **Work:** Create `firmware/` as a PlatformIO project with the pinned toolchain
  (`espressif32@6.13.0`, `M5StamPLC@1.2.0`, `M5Unified@0.2.20`, `M5GFX@0.2.27`,
  `ARDUINO_USB_CDC_ON_BOOT=1`). Copy GateLink's `board_stamplc.*` and its `env:native` seam,
  and record the source commit and MIT notice. Lay out the §7.1 directories with stubs. Add
  structured logging. Add a GitHub Actions workflow that builds `env:stamplc` and runs
  `env:native` tests.
- **Done when:** both environments build in CI, and a placeholder native test passes.
- **Result:** `firmware/`, with the board layer from GateLink commit `a20a71e`
  (`firmware/THIRD-PARTY.md`) and `log/` (FR-DX5) as the first `env:native` module, with
  tests. `partitions.csv` has two OTA slots from the first image, since the table can only
  change over USB (D11, IF-02). `setup()` writes the AW9523B's relay latch off first. FW-05
  adds the AC module. The panel's orientation is left at the library default for BN-01.

---

## 5. Phase 1A — Valve and UV cutover (critical path)

Goal: AquaLink drives the valve and the Viqua with the full interlock, and reports pump
on/off from the Hawkeye H800. The Zen17, the Z-Wave switch, the Mimo2+, and their Indigo
scripts are gone. Every other sensor is wired too, with its feature in `observe` until its own
phase.

### Firmware

#### [x] FW-02 Config and NVS store

- **Depends on:** FW-01
- **Covers:** FR-C1, FR-C2, FR-UV7 (persistence), §7.4
- **Work:** Config schema with compile-time defaults, a version number, and migration or
  reset-with-warning. Range-checked setters. Latched-fault persistence that survives reboot.
  Throttled commits. A monotonic time source kept apart from wall-clock time. Leave room for
  the multi-point calibration table that FW-09 adds. Native tests use a fake NVS backend.
- **Done when:** native tests cover defaults, migration, out-of-range rejection, and latch
  round-trip.
- **Result:** `config/config` (the §4.6 key table with frozen ranges, all-or-nothing batch
  apply, cross-key rules; local settings `control_mode`, `device_id` and an 8-point
  calibration table per channel for FW-09), `clock/clock` (monotonic time across the tick
  wrap, wall time as an anchor that NTP can step) and `storage/nvs_store` ("cfg" as tagged
  records under a schema number with CRC; "latch" written through). All in `env:native`
  with tests against a fake NVS; `storage/nvs_backend_esp` is the device backend. A
  corrupt, newer or unmigratable record resets to defaults and reports a warning for
  `config_reset`; a bad single value takes its default. **An unreadable latch record sets
  every latch** (fail closed, FR-UV7). Commits wait 5 s after the last change, at most one
  a minute, and at most 5 min behind. `alerts::Now` is now `clock::Now`. Broker credentials
  join the local settings in FW-07.

#### [x] FW-03 UV and valve interlock state machine

- **Depends on:** FW-01, FW-02, FW-04 (alert interface)
- **Covers:** FR-UV3 to FR-UV8, FR-V3 to FR-V9, FR-A6, R-LEGACY-3
- **Work:** `logic/interlock.cpp` as a pure state machine driven by DI 1, DI 2 and DI 5,
  commands, and time. UV warm-up and timeout, minimum on- and off-time, the latched UV fault,
  UV-sense plausibility, valve states, valve modes with no force-open, control mode
  (`manual` never reopens or repowers by itself, contract §4.0),
  transition dwell, the valve circuit fault, and valve-branch loss with its suppression of
  FR-V7 and FR-UV8. Boot always starts closed. Only a panel input clears a safety latch.
- **Done when:** native tests cover every fault, every exclusion (UV off, warming), branch
  loss, reboot with a stored latch, the rule that no MQTT command clears a safety latch, and
  that `manual` mode never opens the valve without a request.
  This is the safety core: tests are exhaustive and reviewed before merge. Split into two
  sessions (UV, then valve and branch) if one runs long.
- **Result:** `logic/interlock.{h,cpp}` in `env:native`, with 48 tests in
  `test/test_interlock` that drive a simulated Viqua, series contact, valve sense and branch
  fuse. Latches persist through FW-02's `LatchStore` before the alert is raised; only
  `panelClear()` clears them, and the tests try every command, ack and panel action against
  each latch in both control modes. Choices the PRD left open: every close is immediate
  and the dwell gates only opening; the branch latch uses `valve_fault_debounce_s`; DI 1
  and DI 2 are trusted only after the branch has been live for `uv_sense_settle_s` (their
  debounce lags DI 5's); the minimum off-time also runs from boot, so `auto` restores UV
  after 300 s by default; UV commands during a mains-loss or panel shutdown are `deferred` and
  apply when the hold ends. Not here: FR-UV5 lamp hours and `lamp_age` (FW-21), and
  persisting the UV and valve modes (the interlock exposes `persistedModes()` and a revision
  for FW-06).

#### [x] FW-04 Alerts and health roll-up

- **Depends on:** FW-01, IF-01
- **Covers:** FR-D6, FR-D7, FR-UI2 (trigger)
- **Work:** Alert registry: latched with timestamps, individually acknowledgeable,
  rate-limited, and flagged safety (panel clear only) or informational (HA can ack). Roll-up
  to `ok`, `attention`, or `fault` with a reason. A log-only flag per alert, for Phase 2.
- **Done when:** native tests cover latching, ack rules by class, rate limiting, and roll-up.
- **Result:** `firmware/src/logic/alerts.{h,cpp}` in `env:native`, with
  `test/test_alerts`. One fixed slot per catalog ID, no heap. Producers see `AlertSink`;
  `notifySeq()` is the rate-limited notify signal and `forceAlertPage()` the FR-UI2 trigger.
  No ack removes a safety alert, from either source; only the interlock's `clearSafety()`.
  Contract revision 4 fixes the §5.3 roll-up wording (an unacked alarm faults; an acked one
  still active is attention). `Now` moved to FW-02's `clock/clock.h`.

#### [x] FW-21 UV lamp hours and lamp age

- **Depends on:** FW-02, FW-03, FW-04
- **Covers:** FR-UV5; contract §3.2 (`lamp_h`, `lamp_d`, `lamp_replaced_ts`, `lamp_status`),
  §4.4 `lamp_replaced`, §5.4 `lamp_age`
- **Work:** `logic/lamp.cpp`, Arduino-free, fed each logic tick with the interlock's UV
  power output and `clock::Now`. The Viqua reports nothing about its lamp, so these are
  AquaLink's own figures (contract §3.2):
  - **Lamp hours:** monotonic time with the AC relay on, never wall-clock time, so an NTP
    step can't change it (§7.4).
  - **Days since replacement:** from `lamp_replaced_ts` on the wall clock. Decide and
    document what `lamp_d` reports when the wall clock was unknown at the replacement.
  - **`lamp_age`:** an info alert, `warning` past `lamp_warn_d`, rising to `alarm` past
    `lamp_alarm_d`. HA can acknowledge it; `lamp_replaced` resolves it.
  - **`lamp_replaced`** (from `cmd/service` and the panel): zero the hours, set the
    timestamp, persist at once.
  - **Persistence:** a small NVS record through FW-02's backend. Commit hours on a slow
    cadence (flash wear), and flush before an OTA reboot. Document the most an unplanned
    reset can lose.
  - **The lamp already installed:** decide at DP-02 how its age is entered. Either a
    console setting for the replacement date, or accept a count from cutover.
  - **Worth considering:** a count of lamp starts. Each UV power cycle shortens lamp life,
    so starts belong next to hours. A new `state/uv` field needs a contract revision.
- **Done when:** native tests cover hours accruing only while powered, a wall-clock step
  leaving hours unchanged, the warning and alarm thresholds raising `lamp_age` at the right
  severity, `lamp_replaced` resetting and resolving it, the wall-clock-unknown case, and a
  reboot restoring the counts within the documented loss.
- **Result:** `logic/lamp.{h,cpp}` in `env:native`, with 25 tests in `test/test_lamp`. One
  "lamp" NVS record (hours, starts, epoch, monotonic age, CRC). Choices made:
  - **Wall clock unknown at a replacement:** `lamp_d` counts on a monotonic age, persisted
    with the hours; `lamp_replaced_ts` is null until the wall clock is known, then
    back-dated by that age. The same age carries `lamp_d` through a boot with no RTC.
  - **No record (first boot, or unreadable):** counts from now, `lamp_replaced_ts` null.
    This is the "count from cutover" for the installed lamp; `enterReplaced(date, hours)`
    is the console option for DP-02, which needs a known wall clock. FW-19 wires the
    console command.
  - **Commit cadence:** hourly, and at once on a replacement or an entered date. An
    unplanned reset loses at most 1 h of hours and age, and the starts within it.
  - **`lamp_age`** is raised on a change of status (warning at `lamp_warn_d`, alarm at
    `lamp_alarm_d`, both inclusive) and resolved when it returns to ok.
  - **Lamp starts** are counted and published as `lamp_starts` (contract revision 6,
    PRD v0.13), reset with the hours.
  FW-06 calls `tick()` with `outputs().uv_power` and `flush()` before an OTA reboot; FW-07
  publishes `view()`.

#### [x] FW-05 Board additions: AC relay, relays-off-first, inputs, watchdog

- **Depends on:** FW-01
- **Covers:** FR-A4, FR-A7, FR-DI3, FR-UV1, §7.2 I²C ownership
- **Work:** Driver for the AC module's PI4IOE5V6408 at 0x44 (`REL_EN` on P2). The first
  statement of `setup()` writes every relay off on both expanders and logs the result. DI
  debounce. Hardware watchdog. The `io` task is the only owner of the internal I²C bus.
- **Done when:** builds, and BN-02 confirms the relays-off write on hardware.
- **Result:** Builds; the hardware half is BN-02's.
  - **Relays off first:** `board_relays_off_early()` writes the AW9523B latch, then the AC
    expander's output latch (0x44, register 0x05), and returns a result for each.
    `no_ack` on the AC side means the module isn't fitted.
  - **AC relay driver:** `board_ac_begin()` checks the AC expander's ID, then sets REL_EN's
    latch low before making it a driven output. `board_write_ac_relay()` is one register
    write. The status light stays dark at its reset default.
  - **Input debounce:** `board/debounce` is Arduino-free, with 9 tests in
    `test/test_debounce`. Each input needs N agreeing reads at 25 Hz, and is invalid until
    it settles. The counts are fixed in code, since no config key may change a debounce:
    DI 5 needs 2 (80 ms), every other input 5 (200 ms). DI 5 is faster so that branch loss
    is known before DI 1 and DI 2 show it. After 1 s of failed reads every input goes
    invalid.
  - **Watchdog:** `board/watchdog` is the IDF task watchdog, 5 s with panic. FW-06
    subscribes each task; until then `loop()` is subscribed.
  - **I²C ownership:** every internal-bus board call checks that it runs on the task that
    last called `board_i2c_claim()`. It refuses and counts a call from any other task.
  - **Stand-in `io` loop:** until FW-06, `loop()` reads and debounces the inputs at 25 Hz
    and logs changes. Every relay stays off.
  - **For BN-02:** nothing can energize a relay yet. BN-02 needs a bench build or
    console command to do that, plus a way to force a watchdog reset and a panic.

#### [x] FW-06 Task integration and simulation mode (valve path)

- **Depends on:** FW-02 to FW-05, FW-21
- **Covers:** §7.2, FR-A1, FR-DX1
- **Work:** `main.cpp` and the five tasks with their queues, with the interlock, alerts,
  lamp tracking and board wired together. Persist the UV and valve modes when the
  interlock's `modesRevision()` moves. Modbus is absent in this build. Pump on/off comes from the Hawkeye
  H800 on DI 4 (FR-WP2), since the Zen17 it's wired to today leaves at cutover.
  Simulation mode injects DI states so the interlock can be exercised on a bare board.
- **Done when:** on a bare StamPLC in simulation mode, a scripted UV fault latches, holds
  across a reboot, and clears only from the button.
- **Result:** Both builds compile. The done-when passes on the host, in
  `test/test_controller`; the run on a bare StamPLC is still to do.
  - **Tasks:** `app/tasks.{h,cpp}` run the five §7.2 tasks. Data moves only through
    queues: one-slot mailboxes for inputs, outputs and state, and queues for buttons,
    commands and panel actions. The controller and config are touched only under one
    mutex.
  - **Panel clear path:** the ui task alone writes the panel-action queue, after the confirm
    guard (`ui/confirm`: C, then C again within 5 s; B twice for shutdown or enable). No
    console command kind can clear a latch.
  - **Controller:** `logic/controller` is Arduino-free and holds the interlock, alerts and
    lamp. Both relays stay off until DI 1, DI 2 and DI 5 have settled after boot. After
    that, an invalid input reads as its safe state, so a lost I²C bus closes the valve
    and, past `valve_fault_debounce_s`, latches `valve_branch_fault`. Modes persist in a
    "modes" NVS record whenever `modesRevision()` moves. Boot raises `unexpected_reset` and
    `config_reset` when they apply. Pump on/off is DI 4, and reads null without the branch.
  - **Serial console:** `service/console_cmd` is a stand-in until FW-19, and the comms task
    drains the log queue to USB. Commands: `status`, `uv`, `valve`, `lamp replaced`, `ack`,
    `control … confirm`, `reboot` (flushes first), and `sim …` in the sim build.
  - **Simulation:** the `stamplc_sim` build (FR-DX1) feeds `logic/sim_plant` through the
    real debouncer, and holds both relays off.
  - **Wall time:** the RTC sets it at boot (`clock::unix_from_utc`).
  - **Input polarity:** energized = 1 is assumed; BN-03 confirms it on hardware.
  - **To run the done-when on a bare board:** flash `stamplc_sim`, then `sim lamp bad`,
    `uv on`, and wait about 10 min (min off-time, then the warm-up timeout) until `status`
    shows the latch. `reboot` and check that it holds. `ack uv_fault` and `uv off` are
    refused. C, then C again within 5 s, clears it.

#### [x] FW-07 MQTT and Discovery, Phase 1A subset

- **Depends on:** FW-06, IF-01
- **Covers:** FR-A3, FR-A5, FR-HA1, FR-HA2, FR-M1 to FR-M3
- **Work:** `comms/mqtt.cpp`, `discovery.cpp`, `commands.cpp` for the IF-01 Phase 1A
  subset on espMqttClient 1.7.3 (contract §1.5), connecting as its own broker user (`aqualink_mqtt_user`, contract revision 8).
  LWT and availability, Discovery under one device, command validation that never
  partially applies, and home/away with the stale-means-home fallback. Built so later
  phases add topics without restructuring. The network never blocks `logic`.
- **Done when:** native tests cover command validation and Discovery JSON, and on the bench
  the device appears in HA with the Phase 1A entities. Safety latches show as read-only.
- **Result:** The native tests pass. Bench check in HA, done in HA-01 (2026-12-11): the
  bench unit shows in HA as one device with all 29 Phase 1A entities, and the four latches
  are binary sensors with no control. The pure parts
  are Arduino-free and tested in `test/test_comms`, with ArduinoJson 7.4.3:
  - `comms/commands`: §4.7 steps 1–5 for the 1A topics. A later-phase topic or action is
    `unknown_value`. No action can clear a latch.
  - `comms/payloads`: `state/uv`, `state/valve`, `state/pump`, `state/health` and
    `event/command`, with nulls rather than omitted fields.
  - `comms/discovery`: one device message with the 29 Phase 1A components. Every latch
    entity is read-only, and the tests send every command a component can produce through
    the validator.
  - `comms/away`: the FR-HA2 staleness rule. `comms/publish_gate`: on change, at most
    2 per second, and a 60 s heartbeat.
  The comms task runs Wi-Fi and espMqttClient's synchronous client:
  - **Connection:** `status` with its LWT, a resubscribe on every connect, and Discovery
    plus every state republished on connect and on HA birth.
  - **Commands:** a validated command goes to the logic task, which applies it, decides
    accepted, deferred, rejected or ignored, and sends the result to `event/command`. A
    `cmd/away` heartbeat that changes nothing isn't published.
  - **Credentials:** NVS local settings, set with `net wifi …` and `net mqtt …` on the
    serial console. `net show` never prints a password. On a first boot, `secrets.h` (if
    present) seeds them.
  - **Watchdog:** comms is off the task watchdog, because a TCP connect or DNS lookup may
    block for seconds. logic logs a stall over 60 s instead.
  Choices made:
  - **`state/health` size:** it carries as many alert records as fit the §1.2 limit of
    1024 bytes. That's fewer than 16 when reasons are long; `alert_count` stays the true
    count.
  - **`valve_mode` select:** it shows unknown while the mode is `open_request`, which isn't
    one of its options.
  - **Discovery root:** it sets `qos: 1`.
  Not here: FR-A2's alert buffering through an outage, which waits for the flash event
  ring (IF-02). The Mosquitto user and ACL are HA-01's.

#### [x] FW-08 Local UI

- **Depends on:** FW-06
- **Covers:** FR-UI1 to FR-UI4, FR-UV6 (clear path)
- **Work:** Display pages (summary, alerts, network; pressure and pump pages show "not
  connected" until later phases), forced alert page on fault, buzzer config, confirm-guarded
  fault clear, and confirm-guarded panel shutdown and enable that work with the network down.
- **Done when:** every page renders, and the clear and shutdown actions work with Wi-Fi off.
- **Result:** The native tests pass (`test/test_ui`, 21 cases); the bench check on the
  panel is still to do. The pure parts are Arduino-free:
  - `ui/buttons`: the `Panel` class. A pages (or cancels an armed action), B twice shuts
    down or enables, C twice clears latches, using FW-06's `ui/confirm`. No sequence of A
    and B presses produces a clear. A fault that starts, or a new alert while one holds,
    jumps to the alert page. After 60 s with no press the panel returns home: the alert page
    while the roll-up is `fault`, else the summary.
  - Buzzer, `buzzer` setting (default off): a new alert at `fault` sounds now and every
    10 s until a button press or the fault clears. A new alert at `attention` chirps once. A
    boot with a stored latch counts as new.
  - `ui/display`: four pages of 8 rows by 19 characters: summary, pump and lamp, alerts,
    network. The last row prompts or shows what each button does. Rows can be drawn white
    on red: the header at `fault`, latched rows, and an armed prompt. Pressure and tank show
    "no sensor" until FW-12.
  The ui task gets the alert list from logic's `q_health` mailbox and a network view from
  comms in a new mailbox, `q_net`, published once a second. Presses go io → ui → logic, and
  none of that path waits on comms, so the clear and shutdown work with Wi-Fi down.
  Choices made:
  - **Latches on the alert page** show in red rather than as a word: titles run to 19
    characters.
  - **Prompts** were shortened to fit a row: "C again: clear", "B again: shut down".
  - **Panel orientation:** 8 × 19 assumes landscape at the board layer's 12×16 font; the
    bench check confirms it.
  To run the done-when on a bare board: flash `stamplc_sim` with Wi-Fi unset or out of
  range, page through with A, raise a latch (`sim lamp bad`, `uv on`, about 10 min), and
  check the alert page takes the screen. Then C twice clears it, B twice shuts down, and B
  twice enables.

#### [x] FW-19 OTA and TCP service console

- **Depends on:** FW-06, FW-07. **Gates DP-02:** USB is out of reach once the panel is mounted
- **Covers:** D11, FR-C5, FR-DX6 (TCP), FR-DX2 over the console
- **Work:** OTA into the other app slot, with the upload authenticated by the console
  password and the image's signature checked before switching slots. Trial boot: the image
  marks itself good after its tasks start and it reaches the broker, else it rolls back.
  Confirm on the bench whether the Arduino core's bootloader supports rollback; if not,
  build with one that does. A password-protected TCP console on the LAN, one session at a
  time: log stream and level, raw diagnostics, `control_mode`, calibration, device ID and
  broker credentials, with the panel's confirm-guards. No command clears a safety latch.
  Credentials and the console password live in NVS; first set over USB on the bench.
- **Done when:** on the bench, an image uploaded over WiFi boots and marks itself good; an
  unsigned image is refused; an image that never reaches the broker rolls back; and the
  console changes `control_mode` with a confirm and has no way to clear a latch.
- **Result (2026-12-09, `docs/bench/FW-19.md`):** pass on the bench: a signed upload marks
  itself good, a tampered one is refused, and one that can't reach the broker rolls back
  after 10 min. The bench check found that `Serial.setTxTimeoutMs(0)` stalled the comms
  task whenever USB was plugged in but unread; it's now 1 ms.
- **Result:** The native tests pass; the bench check is still to do, and needs the signing
  key made first (below). The pure parts are Arduino-free:
  - `service/auth`: the password gate. Three wrong passwords lock the console for 30 s,
    doubling to 15 min; a right one resets it. An unset password never matches.
  - `service/ota_update`: the upload. It refuses before writing anything when the build
    has no public key or the size is wrong. It hashes as the image streams into the other
    slot, and commits only when the whole image has arrived and the ECDSA P-256 signature
    over its SHA-256 checks out. A bad signature, a stall of 30 s or a dropped session
    aborts and leaves the running image to boot next.
  - `service/trial_boot`: a new image is marked good once it reaches the broker, and rolls
    back if it hasn't within 10 min. The logic task decides, so a wedged comms task can't
    hold off the rollback.
  - `service/console_cmd`: `quit`, `log on|off`, `log level`, `device id`, `console
    password`, `cal`, and `ota begin|status`. Credentials, device ID, calibration and OTA
    need a trailing `confirm`, so `net wifi` and `net mqtt` now end in it too. Nothing
    parses as a clear.
  Device side:
  - `service/console`: TCP port 2323, one session, password first, 60 s to log in and 15
    min idle. A session sees every console reply, and the log stream after `log on`.
    `ota begin` switches it to binary until the image has arrived; then logic commits what's
    pending and reboots.
  - `service/ota_esp`: `esp_ota_*` for the slot, mbedTLS for SHA-256 and ECDSA. The
    prebuilt bootloader in framework-arduinoespressif32 3.20014 is built with
    `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, so no custom bootloader is needed; the
    bench check confirms it. `verifyRollbackLater()` returns true so the core doesn't mark
    a new image good itself.
  - The console password is a local setting (config record 103; no schema change). It's set
    over USB first, or seeded from `secrets.h`, never from the template's `change-me`.
  - `scripts/ota_keygen.py` makes the key pair: the private key goes to
    `~/.aqualink/ota_signing_key.pem` and the public key to `src/service/ota_pubkey.h`.
    `scripts/ota_upload.py` signs and uploads.
  Choices made:
  - **Password over plain TCP,** as the broker's is (contract §1.5): the LAN is trusted.
    The lockout limits guessing.
  - **OTA rides the console session** rather than a separate server, so one password and
    one listener cover both.
  - **A trial with no broker for 10 min rolls back,** even when the broker is the problem:
    the old image is the one known to work.
  - **No downgrade protection:** an older signed image can be uploaded on purpose.
  To run the done-when on the bench:
  1. Run `ota_keygen.py`, then flash a build with the public key over USB.
  2. Set `console password`, then connect with `nc <ip> 2323`.
  3. Upload a rebuilt image with `ota_upload.py`, then check `ota status` shows the other
     slot and `trial=0`.
  4. Upload with `--tamper`, which changes one byte after signing. It's refused.
  5. Upload with the broker stopped. It rolls back after 10 min.
  6. Over the console, `control auto confirm` works and no command clears a latch.

#### FW-20 BLE service console — dropped

Dropped 2026-12-20 (D35). It was the fallback for when WiFi is down, and USB stays reachable in
the production enclosure, so USB does that job. The ID isn't reused.

#### [x] FW-22 Valve minimum open and closed times

- **Depends on:** FW-03, FW-06, FW-07, FW-19
- **Covers:** FR-V6, FR-V10, RISK-15; contract revision 10 (`valve_min_open_s`,
  `state/valve.pending`, `valve_close_unconfirmed`)
- **Work:** In `logic/interlock.cpp`, time the valve's powered span from DI 1 and hold planned
  closes, UV-off commands, console reboots and OTA restarts until `valve_min_open_s` has
  passed. Protective closes stay immediate. Raise `valve_close_unconfirmed` on an early loss of
  power. The minimum closed time already exists as `valve_dwell_s` (30 s, from any close and
  from boot); add tests that pin it to FR-V6's wording. Show the time left on the panel.
  The warning after an unplanned reset needs FW-23's saved record, so it lands there.
- **Done when:** native tests show that every planned close waits, that every latch, UV not
  ready, branch loss, mains-loss and panel shutdown closes at once inside the minimum, and that
  an early close raises the warning. Tests are exhaustive and reviewed before merge, as for
  FW-03.
- **Result (2026-12-19):** built, with native tests of every cause at every second of the
  minimum. Choices the PRD leaves open: a close asked for before DI 1 has settled waits the
  whole minimum; once the 12 V is gone a close no longer waits, since holding the relay
  charges nothing; and an OTA trial rollback waits like any planned restart. The panel shows
  the countdown for a held close, UV-off or restart. BN-04 checked the held close on the device.

#### [x] FW-23 Relay state through a warm reset

- **Depends on:** FW-22
- **Covers:** G9, FR-A4, FR-A7, FR-A8, D32, RISK-16; contract revision 10 (`state/health.reset`)
- **Work:** SAFETY-CRITICAL.
  - **Saved record:** an Arduino-free module for the RTC-memory record: version, checksum,
    relay states, settings, timers, latch state and the crash-loop count. The boot decision is
    a pure function of the record, the reset reason and the expanders' latches.
  - **Every place that writes a relay off at boot** must follow that decision:
    `board_relays_off_early()`, `M5StamPLC.begin()`'s expander B setup, `board_ac_begin()`,
    `Interlock::begin()`, the controller's wait for settled inputs, and the first `io` pass.
  - **Display start without the GPIO 3 pulse.** Try M5Unified's `clear_display = false`, which
    selects `init_without_reset()`. Check in the installed source that its retries never
    reset the panel.
  - **Settings:** `uv_reset` and `valve_reset` as local settings beside `control_mode`, on the
    console and panel, confirm-guarded.
  - **Lamp:** a held relay isn't a lamp start, and lamp hours carry on.
- **Done when:** native tests cover options A, B and C in both control modes, every reason to
  turn the relays off, a stored latch, timers carried over, validation timing out, and the
  crash-loop guard. Reviewed before merge. BN-08 proves the hardware half.
- **Result (2026-12-19):** built, with native tests of everything above. **BN-08 proved the
  hardware half.** First flashed later that day, with both relays off
  (`docs/bench/README.md`, Bench state). From the installed source:
  - **`clear_display = false` isn't enough.** M5GFX 0.2.27 skips the panel reset on its first
    try, but a failed detection retries with the reset, and its scan for other boards drives
    GPIO 3. Firmware therefore also freezes the pin high (`gpio_hold_en`) while the display
    starts, then reads both latches back and turns everything off if either changed.
  - **The early boot code could pulse GPIO 3 itself:** it made the pin an output before setting
    it high. The order is now reversed.
  - **`M5StamPLC.begin()` turns K1 off** in its expander setup, so a boot that holds the valve
    calls the library's other start-up steps without that one.
  - **A backstop timer** restarts with every relay off if a held boot hasn't validated 12 s
    after the relays were held, in case it hangs before the tasks run.
  - Choices the PRD leaves open: a crash loop also sets both modes off in flash, so a power
    cycle doesn't end it; `reason` is `null` after a power-on if `uv_reset` is `off`; a lamp
    start is now saved at once, because after a held reset nothing would count it again. The
    panel has a fifth page, "Reset", where C twice steps through the settings.

#### [x] FW-25 Feature activation, remote configuration and soak telemetry

- **Depends on:** FW-06, FW-07, FW-19. **Do this first of the remaining firmware**
- **Covers:** FR-C8, FR-C9, FR-DX7, FR-C1, D34; contract §3.8, §4.6, and a new revision
- **Work:** Write the contract revision first, then the code.
  - **Feature settings:** `pressure`, `pump`, `mains`, `droplet` and `temperature`, each `off`,
    `observe` or `on` (FR-C8). Local settings beside `control_mode`: console and panel,
    confirm-guarded, never over MQTT. Default `off`; a missing or bad value reads as `off`.
    Discovery offers a feature's entities only while it isn't `off`.
  - **Isolation:** nothing a feature produces reaches the interlock, except `mains` at `on`,
    which drives the mains-loss hold the interlock already has.
  - **Log-only per alert,** set from the console and saved, so Phase 3 alerting (FW-18) is a
    settings change. Safety alerts can't be made log-only.
  - **`cmd/config` and `state/config`** (contract §3.8, §4.6), which no task owned.
  - **Bench data reset** (FR-C9): one confirm-guarded console command.
  - **Telemetry** (FR-DX7): free heap, its lowest value and the largest free block in
    `state/health`, and every task's lowest free stack on the console. Today firmware reports
    no heap figures, so a soak couldn't show a leak.
  - **Contract revision** for the new `state/health` fields and the feature settings. Also
    correct §4.0, which says USB can't be reached (D35).
- **Done when:** native tests cover the default, a bad saved value, each feature at each
  setting, that `observe` never notifies or moves a relay, that the data reset can't touch a
  safety latch, and `cmd/config`'s all-or-nothing rule. On the bench, HA plots free heap.
- **Result** (2026-12-20, `docs/bench/FW-25.md`): done. For later tasks:
  - `firmware/src/logic/features.h` lists what a feature's task has to register.
    `Controller::requestMainsLoss()` is FW-15's only way to the interlock.
  - Discovery is 24.6 KB with every feature on, in a 32 KB static buffer, and sending it takes
    another block as large. Check both as entities are added.
  - The panel has a page for each feature, after "Reset": C twice steps its setting. Log-only
    per alert is console only.

#### [x] FW-26 Spare relays and inputs

- **Depends on:** FW-25 (its contract revision covers these topics too), FW-23
- **Covers:** FR-A9, FR-DI4, D36, FR-A7, FR-A8
- **SAFETY-CRITICAL:** K2–K4 share one output register with K1, the valve relay, and FW-23's
  warm-reset code treats any of them on at boot as a mismatch and turns every relay off. Reviewed
  before merge, as for FW-23.
- **Work:**
  - **Relays K2–K4** (FR-A9): `on` and `off` from HA, each with an enable setting. The command
    path can't name K1 or the AC relay. The `io` task stays the only writer of the register, and
    K1's bit comes only from the interlock.
  - **Inputs DI 6–8** (FR-DI4): the debouncer already reads them. Publish each enabled one.
  - **Warm reset:** add K2–K4 to the saved record under a new version. A valid record holds them
    as they were; K2–K4 differing from it is a mismatch. Every case that turns the relays off
    turns these off too.
  - **`env:stamplc_bench`:** stop making up DI 2, since K4 now drives the real input.
- **Done when:** native tests cover every command against K1 and the AC relay, a disabled relay
  refusing a command, disabling one that's on, K1 never changing with a spare's write, and the
  warm-reset table again with each spare on and off. BN-09 repeats the hardware half of BN-08.
- **Result** (2026-12-20): done on the host; not yet run on hardware. For later tasks:
  - **The first update to this build turns every relay off**, because the saved record has a new
    version. Rolling back does the same.
  - A valid record holds a spare even when `uv_reset` is `off`. So with K4 as the Viqua contact,
    a reset that turns UV off leaves K4 at ready, and `uv_sense_fault` latches unless HA drops K4
    within `uv_sense_settle_s`. HA-09 has to do that after such a reset too, if it uses option A.
  - `bn08.py prep` relied on the made-up DI 2. Its header says what now has to drive it. `listen`
    and `hold` work with K4 left on.
  - The enables are `spare <name> enable|disable confirm` on the console, and a panel page each
    after the features. The relays themselves switch only over MQTT.
  - Discovery is 26.5 KB with every feature and spare on, and 31.7 KB of the 32 KB buffer with the
    longest device ID. The next task that adds entities has to raise `kDiscoveryMaxBytes`.

#### [x] FW-27 Water-system control and interlock test

- **Depends on:** FW-26. **Gates BN-09** and FW-28. **Safety path: reviewed before merge, as for FW-03**
- **Covers:** FR-A10, FR-UV9, FR-C1 (operating settings), FR-V9, D37, D38, D40, contract revision 14
- **Decided 2026-12-22.** The controls review is settled; [`UI-recommendations.md`](./UI-recommendations.md)
  has the reasoning, and the PRD and contract have the result.
- **Work:**
  1. **Planned UV-off with the interlock test** in `interlock`. Everything protective still opens Relay 1 in
     the same tick, during the test too. Add the `interlock_fault` latch: a record from before it must
     load with the four older latches intact.
  2. **System on and off, and the saved panel hold.** A panel shutdown sets the UV mode to `off` in `auto`
     too; today a power cut or restart undoes it.
  3. **`cmd/system`, `cmd/setting`, `state/system`** and their entities. Check the Discovery message against
     its 40 KB buffer first, and grow or split it if needed.
  4. The console gets `system on|off`.
- **Tests, `env:native`:** pass, fail and inconclusive; each protective cause during the test; DI 2 stuck at ready;
  a reset in every phase; the hold and the saved off through a power cut in both modes; HA and the console
  refused under a hold; retained commands refused.
- **On the bench:** a passed test with the switch as the Viqua contact, one stuck contact (the switch left at ready:
  FR-UV8 latches), and 12 V kept on DI 1 with DI 2 at not ready (`interlock_fault` latches). Test
  `cmd/uv` from HA, and ask Jeff which HA control didn't seem to work.
- **Done when:** the tests and bench steps pass, and the review finds no path that holds Relay 1 past the limit.
- **Result (2026-12-22):** passed on the bench, in [`docs/bench/FW-27.md`](./bench/FW-27.md). With 12 V held on
  DI 1, Relay 1 opened 9.52 s after UV. Still open: which HA control didn't seem to work for Jeff.
  - **Discovery** is 37.2 KB with everything on and 44.4 KB with the longest device ID. The buffer grew from
    40 to 48 KB, which costs 8 KB of heap. The bench unit had 127 KB in one block before that. The next
    task to add entities (FW-13 or FW-14) should shorten or split the message, not grow it again.
  - **The hooks for FW-28** are `interlock::Source::Panel` on the system, UV and valve commands. They set
    and release the hold, and are tested. No screen calls them yet: B still does the immediate off.

#### [x] FW-28 Panel screens

- **Depends on:** FW-27. **Gates BN-09**
- **Covers:** FR-UI1 to FR-UI4
- **Work:** Replace the text pages with the overview, control, confirm, alerts, sensors and device screens in
  [`img/panel-proposal.svg`](./img/panel-proposal.svg). Remove the settings pages. Keep the page and button logic
  Arduino-free. Draw only what changed, so the screen doesn't flicker or hold the SPI bus. Try the StamPLC's
  RGB status light in the banner color, and keep it if it shows through the door. Rewrite
  [`User-guide.md`](./User-guide.md).
- **Done when:** every screen is right on the bench, Jeff can read the overview through the smoked door, C clears
  a latched fault from any page, and the guide matches.
- **Result (2026-12-22, [`docs/bench/FW-28.md`](./bench/FW-28.md)):** pass. `firmware/scripts/panel_preview.sh`
  draws every screen on the host with the firmware's own code. PRD v0.29 has what building it settled.
  The status LED is dim in room light: judge it in the closet at DP-02.

### Bench

Record each result in `docs/bench/<task-id>.md`: setup, method, raw numbers, verdict.

#### [x] BN-01 Bench build and bring-up

- **Depends on:** FW-01, the reviewed schematic, IF-02 (closed: no SD card)
- **Covers:** §4.4, §6.1, §6.5, RISK-9, RISK-13, RISK-14, Q5
- **Work:** Build the panel on the bench from the schematic, so the bench build becomes the
  installed panel: DIN layout, screw terminals for all external connections, the valve-branch
  fuse, the Grove breakout, the RS485 connector, mains segregation, labels on every terminal.
  Check power connections for shorts before first power. Flash the scaffold and exercise the
  display, buttons, relays, DIs, INA226, LM75, RTC and the AC relay. No SD card is fitted
  (D29). Check whether
  GPIO.EXT is usable with the AC module on the bus header.
- **Done when:** continuity and short checks are recorded, every peripheral responds, and
  the GPIO.EXT answer is recorded.
- **Result (2026-12-09, `docs/bench/BN-01.md`):** pass. All internal I2C devices, relays
  K1–K4, the AC relay, DI 1–8 and the RTC check out with the bench-only
  `env:stamplc_bringup` tool. The AC module passes GPIO.EXT through, but the 120 V breaker
  blocks it in this layout, and it is not needed (RISK-9, Q5): for DOC-01.

#### [x] BN-02 Relay state through reset

- **Depends on:** BN-01, FW-05
- **Covers:** RISK-8, Q6, FR-A7
- **Work:** With Relay 1 and the AC relay energized, force a watchdog reset and a panic.
  Check whether each expander holds its outputs, and confirm the relays-off write opens them
  before anything else runs.
- **Done when:** both expanders are characterized and the relays open within a measured time
  after reset. **A failure triggers the D2 fallback review.**
- **Result (2026-12-09, `docs/bench/BN-02.md`):** pass. Both expanders keep their latches
  through software, panic, interrupt-watchdog and task-watchdog resets, and the early write
  opens K1 and the AC relay about 170–240 ms after the reset (Q6, RISK-8: for DOC-01). The
  early write now retries for up to 20 ms, because after a chip reset the AC expander
  answers about 6 ms after GPIO 3 goes high.

#### [x] BN-03 Input dropout

- **Depends on:** BN-01
- **Covers:** FR-DI1, FR-DI2, RISK-7, FR-C4 (dropout record)
- **Work:** Narrowed 2026-12-10 to DI 3. The 12 V inputs (DI 1, DI 2, DI 4, DI 5) take
  GateLink's bench result on the same StamPLC input (dropout below 5.25 V, the supply's
  floor), which already passes the 2× rule at 12 V; the rail can't sag that far without the
  controller failing first. DI 3 runs at 5 V, where the threshold is unknown and close to
  the drive. Sweep DI 3 from a pot across the mains-sense adapter's VBUS and record dropout
  and pick-up at the terminal.
- **Done when:** DI 3 has 2× margin in LED current, not voltage. The input's 6.2 kΩ shunt
  across the LED means LED current is about (V − 2·Vf) / 6.2 kΩ, so it starts near 2 V and
  a voltage ratio says little about margin. At USB's 4.75 V minimum, 2× current
  margin means dropout below about 3.4 V. Otherwise the mains-sense adapter changes to 12 V
  (D27 allows either), and FR-DI2 is corrected either way. **Buffering is needed only if
  the 12 V adapter can't be used; that triggers the D2 fallback review.**
- **Result (2026-12-10, `docs/bench/BN-03.md`):** pass. DI 3 drops out at about 2.45 V and
  picks up at 2.60 V, so a 5 V USB adapter has 6–10× LED-current margin at 4.75 V. FR-DI2
  is restated in LED current and RISK-7 is retired (PRD 0.16).

#### [x] BN-04 Valve branch and interlock with a Viqua switch

- **Depends on:** BN-01
- **Covers:** FR-UV2, FR-UV3, FR-UV6, FR-V1, FR-V2, FR-V7, FR-V8
- **Narrowed (2026-12-19):** the brownout test and the fuse-short test are dropped, along with
  the dummy load. D31 put the valve on its own supply, so its current no longer loads the
  controller's 12 V, and RISK-12 retires by design. Shorting the branch would only test the
  fuse maker's rating. What's left is the wiring and the firmware's response to it.
- **Work:** Wire the branch as FR-UV2 draws it, with an SPDT switch as the Viqua contact: COM
  on the fused 12 V, NC to DI 2, NO to K1 COM, and K1 NO to DI 1. DI 5 stays on the fused
  12 V. With `env:stamplc`:
  1. UV off, switch at not ready: DI 2 on, DI 1 off, and an open request is refused.
  2. UV on, switch to ready inside the warm-up window, open: K1 closes and DI 1 comes on.
  3. Switch to not ready with the valve open: DI 1 drops with the contact, K1 opens, and
     `uv_fault` latches and clears only at the panel.
  4. Lift DI 1 with the valve open: `valve_circuit_fault` latches after 5 s.
  5. Pull the branch fuse: DI 5 drops, `valve_branch_fault` latches after 5 s, no other valve
     or UV fault is raised, and the controller doesn't reset.
- **Done when:** each step gives the PRD's response.
- **Result (2026-12-19, `docs/bench/BN-04.md`):** pass. Each step gave the PRD's response, as
  did FR-UV8 and FR-V10's deferred close, with no controller reset.

#### [x] BN-08 Held relays through a warm reset

- **Depends on:** FW-23, BN-02, BN-04
- **Covers:** FR-A7, FR-A8, RISK-16
- **Revised (2026-12-19):** no logic analyzer. The StamPLC and AC module are sealed and already
  wired in the enclosure, so only the screw terminals, the panel and the console can be
  observed. GPIO 3 and the relay drive signals can't.
- **Evidence for each reset:**
  - **Firmware readback:** the console's `last_boot uv=… valve=… reason=…`. A GPIO 3 pulse resets
    the expanders, which can't turn a relay back on themselves. `warm_boot::board_start()`
    reads both latches after the display starts, and any change gives `reason=mismatch` with
    every relay off.
  - **K1's contact:** 12 V on K1 NO (the DI 1 terminal), on a DMM clipped on and left in min/max
    for the whole of the `hold` phase. It's read once, at the end.
  - **Relay clicks:** none from a held relay, in the `listen` phase.
- **Bench image:** `env:stamplc_bench` is `env:stamplc` plus forced resets
  (`bench panic|iwdt|twdt|corrupt|rollback confirm`). It also makes up DI 2 as a healthy Viqua
  would drive it, so a reset that turns UV off doesn't latch `uv_sense_fault` with nobody at the
  switch. DI 1 and DI 5 stay real. **Never run it with a valve or Viqua connected.**
- **Work:** `firmware/scripts/bn08.py` runs each phase and logs to `docs/bench/BN-08-resets.csv`.
  The switch at ready, USB connected, nothing on the AC relay's L out.
  1. `prep`, about 1 h, unattended: a software, panic, interrupt-watchdog and task-watchdog reset
     with options B and A. Then the cases that must turn the relays off: a corrupted record,
     three crashes within 10 minutes, and a USB chip reset. It ends with option C set and the
     valve open.
  2. `listen`, a few minutes, attended: clip the DMM to DI 1 and 0 V, with its auto-off disabled,
     and start min/max. Then listen to one software reset and one panic.
  3. `hold`, about 1.5 h, unattended: option C through 20 software resets, 6 of each crash kind,
     an OTA with its trial boot, and a rollback. Crashes are spaced so that no three fall within
     10 minutes, or the crash-loop guard turns the relays off.
  4. Read the DMM's minimum. Then `powercycle`, attended: unplug USB and cycle the breaker.
  5. Put `env:stamplc` back in both OTA slots, so no rollback can return to the bench image.
- **Done when:** every held reset reports the relay held, with no `mismatch`, no click heard and
  the DMM's minimum still 12 V, and every must-off case turns the relays off. **If a held relay
  drops, the defaults go back to option A** (`uv_reset` off, `valve_reset` close) and Phase 1A
  continues with that.
- **Not provable from outside:** a dropout too short to hear or for the meter to catch, and one
  on the AC relay's contact, which has no load on it. The valve and the Viqua are watched
  through a restart at cutover (DP-02 step 6).
- **Result (2026-12-19): pass** ([`bench/BN-08.md`](bench/BN-08.md)). Both relays held through
  40 of 40 `hold` resets, with a DMM minimum of 12.14 V, and every must-off case turned them off.
  The defaults stay at option B.

#### [x] BN-09 Full-build bench test

- **Depends on:** FW-09, FW-12 to FW-17, FW-24 to FW-28, FW-30 to FW-33, FW-35, BN-04, BN-08
- **Covers:** FR-A1, FR-A4, FR-C8, FR-C9, FR-UI3, FR-UI4, FR-PW1 to FR-PW5, FR-P6, FR-WP2
- **Work:** The first run of the complete image, on the bench panel. Update the bench state in
  `docs/bench/README.md` first. Attended:
  1. **Interlock again:** BN-04's steps on this image, with every feature `on`. **Use the manual
     switch, not K4,** so the controller doesn't drive the input under test.
  2. **What BN-05 left open:** lift the NC wire (DI 2). With WiFi off, raise a UV fault, then
     check the latch, the panel clear, and the panel shutdown and enable.
  3. **P2:** AI2 has only been jumpered to AI1, so ΔP has always read about zero. Take the jumper out, put a
     different signal on AI2 (the pot wiper), and check ΔP and auto-zero.
  4. **Mains sense:** the real adapter on DI 3 in place of the pot. Unplug it for less than
     `mains_loss_delay_s`, then for longer, with `mains` at `observe` and then at `on`. Only
     `on` closes the valve and turns UV off. Move the Viqua switch to not ready when UV goes
     off, or `uv_sense_fault` latches.
  5. **Pump:** a resistive load through the CT, under 20 A and switched on and off, for on/off,
     cycle records and the baseline.
  6. **Temperature:** done 2026-12-25 on the real board and probes
     ([`Temp-input-board-review.md`](./Temp-input-board-review.md) §6): a resistor, open and shorted.
  7. **Activation:** step each feature through `off`, `observe` and `on`, and check its entities
     and alerts in HA. Lift one RS485 data wire (A or B) in each setting. Don't pull PWR-485: the
     Waveshare would lose power with 5 V still on its inputs.
  8. **Data reset:** run it with a safety latch set. The latch holds; the bench data is gone.
  9. **System control in `auto` and `manual`:** on and off from HA and the panel, with the interlock test each time. Cut
     controller power while off, and while off and locked at the panel: nothing comes back on, and HA is refused only while it's locked. Then cut it while on, in
     `auto`: UV and the valve return by themselves.
  10. **Spare I/O:** each of K2–K4 from HA, enabled and disabled, and a signal on each of DI 6–8.
  11. **Held relays again:** rewire K4 as the Viqua contact, then run a short BN-08 with K4 on
     and option C set: one software reset, one of each crash kind (spaced, so the crash-loop
     guard stays out of it), a corrupted record and a power cycle. The first four hold K1, K4
     and UV; the last two turn everything off.
     Then two cases where the relays differ, each with one software reset and one panic:
     - **Option B, K4 on:** K1 drops and K4 stays on, in one register write. K1 then reopens,
       though start-up skipped the relay expander's setup because K4 was held.
     - **UV off and the valve closed, K2 on:** K2 stays on through the display's start-up. K4 is
       off here, so DI 2 reads not ready.

     Put the release image and the default options back.
- **Done when:** every step gives the PRD's response, and the lowest free heap and stacks are
  recorded with every feature `on`.
- **Not provable here:** the valve's real load, the Hawkeye H800 on DI 4, real pump starts, and
  pressure that rises with the pump. Those wait for DP-02 to DP-06.
- **Result (2026-12-27): pass** ([`bench/BN-09.md`](bench/BN-09.md)). Every step gave the PRD's response, with no firmware
  fault. Lowest free heap 84,276 bytes; the tightest stack against its look-into mark is `comms`, with 1,892 free.

#### [x] HA-09 Bench activity driver

- **Depends on:** HA-01, FW-12, FW-14, FW-15, FW-25, FW-26. **Gates BN-05**
- **Covers:** BN-05's activity, with nobody at the bench
- **Why:** from 2026-12-09 to 12-20 the bench sat mostly idle, because activity needed someone
  there. A soak of an idle controller proves little.
- **Work:** A temporary HA package, separate from `mc_aqualink_package.yaml`, with one switch to
  start and stop it. HA does this because the broker lets only HA publish commands (contract
  §1.5). It runs against the production image, through FW-26's spare relays:

  | Activity | How | Starting schedule |
  |---|---|---|
  | Viqua contact | K4 follows UV power: on after a simulated warm-up, off as soon as UV goes off | With every UV change |
  | Valve | `cmd/valve`, closed and then open again, with UV held on | Closed 2 min, every 30 min |
  | System off and on | `cmd/system` off with the interlock test, then on past `uv_min_off_s`; the valve opens by itself | Once a day |
  | Pump cycles | A smart plug switching a load through the CT, with K2 driving DI 4 in step as the H800 would | On 3 min, every 20 min |
  | Generator transfer | `switch.shop_al_mains_sim` cuts the mains adapter that feeds DI 3 (in place of K3, Jeff 2026-12-27) | Off 25 s, every 6 h. Under `mains_loss_delay_s`, so nothing shuts down |
  | Mains-loss shutdown | The same, for longer than `mains_loss_delay_s`, then UV and the valve return by themselves (`auto`) | Once a day |
  | Flow | The live Droplet feed, as it comes | — |
  | Pressure | The spare MIPAN at a steady pressure above `lp_warn_psi` | — |

  - **Checks itself:** after each action it compares the device's state with what's expected, and
    counts passes and failures. It stops on a safety latch or the first mismatch, so the evidence
    isn't overwritten.
  - **Timing:** K4 has to drop within `uv_sense_settle_s` (5 s) of UV going off, or
    `uv_sense_fault` latches. Skip UV and mains actions during BN-05's planned link outages, when
    HA can't move K4.
  - **Records** uptime, boot reason, free heap and largest block for the whole run.
  - **Load through the CT:** about 1–2 A and safe to leave unattended for a week, such as
    incandescent bulbs. Not a heater or heat gun. It's the only 120 V load: keep mains off the
    StamPLC's relay terminals (PRD §6.5).
  - **Bench wiring:** K4 replaces the manual switch, wired the same way: COM on the fused 12 V, NC
    to DI 2, NO to K1 COM. K4 off therefore means not ready, as with the Viqua. K2 switches the
    fused 12 V to DI 4. Record it in `docs/bench/README.md`.
- **Left attended:** faults that latch, because only the panel button clears them. The exception
  is the last step of BN-05, where HA drops K4 with the valve open.
- **Done when:** it runs for 24 hours unattended with every check passing, and a planted mismatch
  stops it. Remove the package after BN-05.
- **Result (2026-12-28): pass** ([`bench/HA-09.md`](bench/HA-09.md)). 24 hours with all 503 checks passed and no slot missed,
  through one planned HA restart. With K2 disabled, the driver stopped 20 s into a pump cycle.

#### [x] BN-05 Release soak

- **Depends on:** BN-09, HA-09, and HA-02 and HA-03 where they change what the device must publish
- **Covers:** Phase 1A acceptance, FR-A1, FR-A4, FR-DX7, D34
- **Re-scoped (2026-12-20).** This was a 72-hour soak and fault list on the Phase 1A firmware.
  Most of the fault list has passed since it was written:

  | Original item | Where it stands |
  |---|---|
  | Branch fuse, not ready past warm-up, valve power lost inside its minimum open time | Passed, BN-04 |
  | Watchdog reset with the valve open, each FR-A8 option; controller power cycle | Passed, BN-08 |
  | Broker stopped | Passed for 31 minutes, FW-11 |
  | NC wire opened; WiFi lost | To BN-09 |
  | 72-hour soak | **Not met.** From 2026-12-09 to 12-20 the valve relay was on for about 5.5 h and UV for 6.3 h, and FW-22 and FW-23 arrived only on 12-19 |

- **Shortened to 72 hours (Jeff, 2026-12-28).** It was 7 days, a judgement with no calculation behind it. Four more days
  add little: a clean 3 days shows failures are rarer than about one a day, a clean 7 about one every 2.3 days. Nothing found
  in the firmware needs a week to appear, HA keeps recording heap after installation, and DP-03 watches the installed unit for two weeks.
- **The clock started with HA-09's run, 2026-12-27 17:46 local, so 72 hours end 2026-12-30 17:46.** That run met the conditions
  below: clean build `3d5dcac` in both slots, `auto`, every feature `on`. The commit is tagged `v0.1.0`. The soak can run on past
  72 hours while the other work before DP-02 is finished.
- **Work:** Build the release image from a clean, tagged commit and put it in both OTA slots.
  Run it for **at least 72 hours** in `auto` control mode, as it will be installed, with every feature `on`, UV on, the Viqua switch at ready and
  the valve open most of the time. Nobody has to be at the bench while it runs:
  - HA-09 cycles UV, the valve, the pump load and mains sense, and checks each result.
  - Break WiFi once for at least 30 minutes, by blocking only the controller at the router. **Don't stop the live broker:**
    Droplet, YoLink and GateLink use it too. The separate broker outage was dropped (Jeff, 2026-12-28), because FW-11 passed
    31 minutes through a forwarder and FW-34 passed 30 s. A long broker loss with WiFi up isn't tested on the final image.
  - Restart once from the console with the valve open.

  As the last step, HA drops K4 with the valve open: `uv_fault` latches and the valve closes.
  Someone then clears it at the panel. To finish, run the bench data reset, set the features as
  DP-02 wants them, restart, and check the result.
- **The clock restarts** on any firmware change or unexplained event. Planned faults and
  settings changes don't restart it.
- **The 72-hour rule applies only here,** on the bench before installation. It's a step in this
  plan, not something firmware enforces. Once the panel is installed, DP-03's two weeks take over.
- **Done when:** 72 hours pass with no unexplained reset, no false latch or alert, every HA-09
  check passed, and free heap and its largest block level after the first day. **This
  is the gate for DP-02, and the soaked image is the one that gets installed.**
- **Result (2026-12-30): pass** ([`bench/BN-05.md`](bench/BN-05.md)). 72 hours with 1,493 checks passed and none failed, no latch, no unplanned
  restart or alert, and level free heap. The WiFi block, console restart, UV fault latch and panel clear passed too. The bench data
  reset has run and the features are set for DP-02.

### Home Assistant

#### [x] HA-01 Package skeleton, valve and UV dashboard, alerts

- **Depends on:** IF-01; live data from FW-07
- **Covers:** FR-HA1, FR-D6, FR-M3, §8.3, RISK-3 mitigation, G7
- **Work:** Create `packages/mc_aqualink_package.yaml`. Publish home/away to `cmd/away`
  (retained) from HA's existing presence source. Add AquaLink's Mosquitto user and the
  contract §1.5 ACL. Dashboard for valve, UV and health.
  Notifications driven by the roll-up, with a distinct, prompt alert for a latched UV fault,
  since it means no water until someone visits the panel. Pump on/off from DI 4. List every
  Indigo alert for this subsystem and confirm each has a replacement, except the
  low-pressure alert, which returns in HA-02.
- **Done when:** every Indigo alert other than low pressure has an HA equivalent, checked off
  in the PR.
- **Result (2026-12-11):** `mc-home-assistant` branch
  `mc-aqualink-ha-01`. The package and the admin-only `MC AquaLink` dashboard
  (`/mc-aqualink`) are live on the MC server. Notifications go to Jeff's iPhone.
  - **Home/away:** no presence source works on the MC server (both `person` entities
    report `unknown`), so away is a manual helper, `input_boolean.mc_away`, published
    retained to `cmd/away` on change, every 10 minutes and at HA start.
  - **Broker user:** AquaLink keeps the existing login `aqualink_mqtt_user`; contract
    revision 8 records it. HA's own users keep `readwrite #`, which the Mosquitto app
    requires.
  - **ACL:** applied 2026-12-11 after full backup `67d87fd8`. The files are in
    `mc-home-assistant/share/mosquitto/`, deployed to `/share/mosquitto/`, with the app's
    `customize` turned on. All five broker clients reconnected (HA, govee2mqtt, AquaLink,
    LRAN, Droplet), and a `cmd/uv` from HA reached the bench unit and its `event/command`
    came back. Rollback: set `customize.active` to false and restart the app. Mosquitto
    warns that the ACL file is world-readable and that a future version will refuse it;
    `chmod 0700 /share/mosquitto/accesscontrollist` from the Terminal & SSH app fixes it.
  - **Indigo alerts** for this subsystem, from the 2026-05 Indigo database, all emails:

    | Indigo trigger | HA automation |
    |---|---|
    | Well Pump Max Cycle Alert (on over 5 min) | `aqualink_pump_long_run` |
    | UV Controller Alarm Active Notify | `aqualink_latched_fault` (critical push), plus the health roll-up |
    | UV Controller Power Off | `aqualink_uv_power_off` |
    | Water Main Valve Open Notify | `aqualink_valve_open_closed` |
    | Water Main Valve Closed Notify | `aqualink_valve_open_closed`, with the close reason |
    | Low Water Pressure Notify | HA-02 |

    New, with no Indigo equivalent: `aqualink_health` (FR-D6 roll-up) and
    `aqualink_offline` (unavailable for 5 minutes).

### Site

#### [ ] DP-01 As-is record, valve current, rollback procedure

- **Depends on:** nothing
- **Covers:** FR-MG1, Q4
- **Work:** Photograph and diagram the current wiring of the Zen17, Z-Wave switch, Mimo2+,
  Viqua, valve, Hawkeye H800, and their 12 V and 5 V supplies. Record the H800's output type
  and wiring so it lands correctly on DI 4 with sourcing wiring (FR-DI1). List the Indigo
  scripts and alerts for this subsystem. **Measure the valve's inrush and travel current on
  its existing 12 V supply** with a clamp meter or an inline meter during a normal open. Plan
  where the new enclosure mounts in the space the Zen17 and Mimo2+ free. Write
  `docs/commissioning/rollback.md`: restoring the Zen17, Z-Wave switch, and Mimo2+ with hand
  tools and no firmware.
- **Done when:** the valve current is recorded for sizing the branch fuse, and the rollback has been read
  through at the panel against the real wiring.
- **Progress (2026-12-17, `docs/commissioning/DP-01.md`):** valve current 0.692 A maximum
  over 250 ms during an open; the start-up peak wasn't resolved. That's 94 % of the AC
  module with the other loads, so PRD 0.20 keeps the valve on its existing UPS-fed 12 V,
  2 A supply (D31), with a 1 A slow-blow fuse.
- **Progress (2026-12-20):** Jeff has most of the rest already, including photos from the original
  install. What's left is to collect it into the record, check it against the wiring as it is now,
  and fill any gap. HA-01's table already lists the Indigo alerts. This repo is public, so keep
  the photos in a private place, and list them in `DP-01.md` by name. `rollback.md` and the
  held-open current aren't recorded here yet.
- **Progress (2026-12-28):** the as-is record exists outside this repo. Jeff will supply it for BN-05. The photos still stay out
  of this public repo.

#### [ ] DP-02 Phase 1A cutover

- **Depends on:** BN-05, BN-06, BN-07, DP-01, HA-01, FW-19
- **Covers:** PRD §12 Phase 1A, Q10, D34
- **Work:** A written step list first, with the manual gate valves as the isolation for any
  window when the motorized valve is unpowered. **Every connection through Phase 2 is made
  here;** only valve, UV and pump on/off go live.
  1. Remove the Zen17, the Z-Wave switch, the Mimo2+, and the Mimo2+'s 5 V supply. Mount the
     panel in the freed space.
  2. Move the Viqua's AC feed to the AC module relay.
  3. Bring the existing 12 V, 2 A valve supply (on the UPS) into the enclosure through a
     gland onto screw terminals, its 0 V to EXCON_COM, and retain its plug (D31). Rewire the
     valve's 12 V to the 1 A fused branch in the reversed order (FR-UV2). Land DI 1, DI 2
     and DI 5. Check that the 1 A slow-blow fuse is the one fitted, and confirm it holds
     through several opens. Record the supply's unloaded voltage.
  4. Land the Hawkeye H800 on DI 4, fed from the valve branch. Its core is solid too, so if the
     pump conductor has to be rethreaded through it, do that with the CT in step 6.
  5. Check whether the MIPAN cases are tied to their ground pins (Q10), then land P1 and P2
     on the Waveshare and the Grove 5 V breakout, wired as BN-06 proved on the bench.
  6. Install the CCT40-203 on one hot leg of the pump feed and land it on AI4 (240 V work:
     breaker off, and an electrician if preferred). Its core is solid, so thread the conductor
     through it. Plug the mains-sense adapter into the generator-backed, non-UPS
     receptacle and land it on DI 3.
  7. Remove the bench wiring from K2–K4, and disable all three (FR-A9). **No spare relay is ever
     wired into the valve branch on the installed panel.** Remove BN-09's probe stand-ins. Leave
     the three divider resistors in place and label the AI6–AI8 terminals, so DP-08 only adds
     probes.
  8. Confirm the image is the one BN-05 soaked and that the bench data reset (FR-C9) has run.
     Set `pressure`, `pump`, `mains` and `droplet` to `observe` and `temperature` to `off`. Enter
     the installed lamp's replacement date, or accept a count from today (FW-21). Check that
     each input reads plausibly.
  9. Turn off **Mute everything** (`input_boolean.aqualink_mute_all`) on the Notifications tab
     of HA's MC AquaLink dashboard. It is on for bench testing, has no timeout, and silences
     the latched safety faults too (RISK-3). Check there that no alert is left at Off by
     mistake and that the four safety faults are at Critical.
     Then verify each Phase 1A function live, including one real UV fault latch and panel clear
     (cut Viqua power after warm-up), and pump on/off against an actual pump run. The UV fault
     must arrive on the phone as a critical alert. Restart once
     from the console with UV ready and the valve open past its minimum: the lamp stays lit and
     the valve closes and reopens (FR-A8).
     Then turn the system off from the panel, ball valve closed first, and record how long the interlock test
     took. If the contact needs more than about 5 s, FR-UV8's settling time is too short as well.
     Last, set `control_mode` to `auto` (D39), **then turn the water system on once.** The mode change alone leaves
     an open request from `manual` one-shot, so the valve wouldn't reopen after a mains loss (BN-09 step 4).
  10. Disable every Indigo script for this subsystem.
- **Done when:** the valve opens only with the UV ready, every BN-04 fault that can be
  safely repeated in place behaves the same, pump on/off tracks the pump, every `observe` input
  reads plausibly, HA shows the system healthy, and Mute everything is off.

#### [ ] DP-03 Phase 1A stabilization

- **Depends on:** DP-02
- **Covers:** the "stable enough" gate before more of the old system goes
- **Work:** Run for at least 2 weeks, including one UPS or generator event if one happens.
  Review the event ring and HA history for unexpected resets, spurious faults, or missed
  transitions. Fix in firmware and repeat if needed.
  Review the `observe` data too: it shows whether the pressure, pump, mains and Droplet inputs
  are ready to activate.
- **Done when:** 2 weeks with no unexplained event. No feature goes to `on` before this.

---

## 6. Phase 1B — Pressure cutover (retires the Mimo2+)

Goal: pressure is calibrated and activated on the transducers wired at Phase 1A, and the
low-pressure alert returns. The firmware tasks here are part of the full build and finish before
BN-09; only DP-04 is done on site.

#### [x] FW-09 Pressure pipeline

- **Depends on:** FW-01, FW-02, FW-25
- **Covers:** FR-P1 (freshness) to FR-P9, FR-C3
- **Work:** `sensors/pressure.cpp`. Ratiometric conversion against AI3, multi-point
  calibration, sensor-fault and rail-fault validity, rolling statistics, ΔP, auto-zero with
  a rolling median, publish throttling, and the low-pressure warning, alarm, and tripped
  detection. Pump state and Droplet freshness are plain inputs, so the module doesn't depend
  on later tasks; with Droplet absent, auto-zero uses the FR-P7 stale-Droplet dwell. Until a
  channel is calibrated, convert with FR-P3's nominal transfer and mark the reading
  uncalibrated, so `observe` shows pressures from cutover.
- **Done when:** native tests run synthetic traces through every path, including stale
  Modbus and an out-of-window rail.
- **Result** (2026-12-20): done on the host, and not called by the firmware yet. For later tasks:
  - `sensors/analog` has the Modbus and rail health with their two alerts, apart from
    `sensors/pressure`, because `pump` and `temperature` share them. FW-14 and FW-24 use it, and
    it runs while any of the three measures.
  - **The PRD left the "stable" band open.** It's `p_stable_band_psi`, 0.5 psi on each
    channel by default (FR-P7). DP-03's `observe` data should show an auto-zero on most quiet
    nights and none during a draw, and the band can be changed from HA if not.
  - The largest auto-zero offset, the low-pressure hold and the frozen-reading limit are settings
    too: `p_autozero_max_psi`, `lp_hold_s` and `ai_frozen_s`.
  - Discovery is now 28.1 KB with every feature and spare on, and 33.5 KB with the longest device
    ID. Its buffer is 40 KB. BN-09 should check that the heap has a block that large to send it.
  - **For FW-13:** FR-FC2's qualifying sample wants "pressures stable" at a flow above 1 gpm. FR-P7's
    `stable` is rarely true then, because 1 gpm moves the tank by about 3 to 4 psi a minute.
    It needs its own rule, such as a slope limit.

#### [x] FW-10 Modbus master and Waveshare driver

- **Depends on:** FW-01
- **Covers:** FR-P1, §6.2 commissioning configuration, §6.3, FR-DX2
- **Work:** Choose eModbus or ModbusMaster and record the license in PRD §16. FC04 polling of
  `3x0000–0007`, change-based freshness per channel, timeout handling. Commissioning routine
  that writes range codes, baud, and address, and reads the firmware version. Raw register
  output over serial and a gated MQTT topic.
- **Done when:** frame building and freshness pass native tests, and BN-06 reads a live
  module.
- **Result (2026-12-10, `docs/bench/FW-10.md`):** pass. AquaLink's own RTU codec, no
  library (PRD §16). The bench module was commissioned from 9600 to 115200 by
  `modbus commission`, and then read at 25 Hz with no errors; AI3 matches the DMM.

#### [x] FW-11 Storage, logging, and time

- **Depends on:** FW-06
- **Covers:** FR-A2, FR-DX2, FR-DX5, §7.4, D12, D29
- **Work:** Event ring and log ring on the flash `storage` partition (D29, FR-DX5), read
  over WiFi through the console, event buffering during MQTT loss with a summary on
  reconnect, RTC with NTP, and the `store` task. Bound flash wear: rings, not files that
  grow. Can land during Phase 1A stabilization;
  it's useful for DP-03's review.
- **Done when:** a 30-minute broker outage produces a reconnect summary and no gap in the
  event ring, and the rings survive a reboot.
- **Result (2026-12-11, `docs/bench/FW-11.md`):** pass. A 31-minute outage with a reboot in
  it gave one summary in HA and an unbroken event ring. The parts:
  - `storage/flash_ring`: CRC-checked records on raw flash, no filesystem. Tests cut the power
    at every byte of a write across a sector change.
  - `storage/flashlog`: 128 KB of events and 256 KB of log, leaving 1.5 MB for FW-17's
    captures, with a wear budget for each ring.
  - `storage/events` and `logic/journal`: the event record, and the outage summary worked out
    from the ring. The journal only watches the alert registry and snapshots.
  - The `store` task owns both rings. Console: `events show`, `log show`, `storage status`.
  - `event/outage` is contract revision 9. An outage closes only when the broker acknowledges
    the summary, so a link that drops again first is still covered.
  - SNTP sets the wall clock hourly and the RTC with it.
  - Losing WiFi now ends the MQTT connection at once, so the outage starts when it did.

#### [x] FW-12 Pressure integration and MQTT

- **Depends on:** FW-09, FW-10, FW-07
- **Covers:** §8.1 `state/pressure`, FR-P8, FR-P9, FR-M4
- **Work:** Add the Modbus poll to the `io` task, pressure to `logic`, and the pressure
  topics, Discovery entities and calibration commands, under the `pressure` feature (FW-25), so a
  missing Waveshare never raises a fault until it's `on`. FR-P9's tripped state takes pump
  on/off from DI 4 until `pump` is `on`, because pressure is activated first.
  FW-09 leaves these to connect (call order in `sensors/pressure.h`):
  - Every good read must reach `sample()`: a queue from `io`, not a mailbox.
  - Call `stop()` from `Controller::setFeature()` when a feature goes `off`, `forget()` from
    `Controller::benchDataReset()` (FR-C9) and `flush()` from `Controller::flush()`.
  - Show `norm_v` on the console: it's the voltage to enter in `cal`.
- **Done when:** on the bench with BN-06's voltage source, pressure entities appear in HA,
  and the Phase 1A interlock behavior is unchanged (BN-09 reruns the fault list on the full build).
- **Result** (2026-12-21): passed on the bench, in [`docs/bench/FW-12.md`](./bench/FW-12.md).
  `logic/controller` owns the pipeline, and `io` queues every good read to it. P1 and P2 shared one
  MIPAN, so BN-09 step 3 is still the first real ΔP. The calibration gauge is unverified.
  - **Discovery size, for FW-14 on:** 29.9 KB with everything on, 35.7 KB with the longest device ID, in a
    40 KB buffer. The contract's remaining entities, about 30, would take roughly another 9 KB, so the
    longest ID will stop fitting before FW-24 is done. The MQTT client also needs a free block that
    large to send it. Shorten the payload or split it before growing the buffer.
  - **For FW-13:** `Controller::pressureTick()` passes no flow, so auto-zero uses the longer dwell.
    Fill `Inputs::droplet_fresh` and `flow_gpm` there, and `interval` in `build_pressure()`.
  - **For FW-14:** FR-P9's pump state is DI 4 whatever `pump` is set to. Change it in
    `pressureTick()`.
  - **For FW-14 and FW-24:** the shared `analog::FrontEnd` runs and stops with `pressure` alone. Widen
    `Controller::pressureMeasures()` for it to any of the three features.

#### [x] BN-06 Waveshare and transducer bench verification

- **Depends on:** BN-01, FW-10, spare MIPAN (BN-00)
- **Covers:** §6.2 bench steps 1–4 and 6, RISK-1, RISK-11, D22, Q1
- **Work:** Run the commissioning configuration. With a precision voltage source standing
  in for the transducers, measure refresh behavior per channel, a 10-minute noise floor, and
  five-point linearity across 0.5–4.5 V. With the spare MIPAN on the Grove 5 V breakout,
  check loading (step 4) and rail noise (step 6). Add the RC filter, then the linear
  regulator, only if the ratio noise approaches the 0.5 psi deadband. If a hand pump is
  available, check the spare MIPAN against the reference gauge at a few pressures.
- **Done when:** the FR-P1 poll rate is fixed from measured data, the FR-C3 table depth is
  decided, and D22 is confirmed or revised. **This gates DP-02**, because the installed
  transducers are rewired there.
- **Result (2026-12-18, `docs/bench/BN-06.md`):** all steps pass. The poll rate is 25 Hz, and
  each channel refreshes that fast. Two-point calibration is enough (0.16 psi left at most).
  Ratio noise is 0.125 psi peak-to-peak or less over 10 minutes, so D22 stands (no filter or
  regulator), and AI1 doesn't load the MIPAN. The MIPAN's own output stood in for the
  precision voltage source.

#### [ ] DP-04 Pressure bring-up in place

- **Depends on:** DP-03, FW-12, BN-06
- **Covers:** FR-C3, FR-P7, FR-P9
- **Work:** No flashing: `pressure` has been in `observe` since DP-02. Compare each MIPAN's output on a
  DMM with the Waveshare reading, and confirm AI3 and ratio noise match the bench. Calibrate
  P1 and P2 against the reference gauge, record the first auto-zero offsets, then set `pressure`
  to `on`.
- **Done when:** pressures in HA match the reference gauge within the calibrated tolerance,
  and the low-pressure warning and alarm are live (HA-02).

#### [x] HA-02 Pressure dashboard and low-pressure alerts

- **Depends on:** HA-01, FW-12
- **Covers:** FR-P9 (HA side), G7
- **Work:** Add pressures and ΔP to the dashboard, and notifications for the low-pressure
  warning and alarm, restoring the alert Indigo gave before Phase 1A.
- **When:** on the bench, before the unit moves to the wall.
- **Done when:** the low-pressure alert fires in a test, and every former Indigo alert for
  this subsystem has an HA equivalent.
- **Result (2026-12-25):** the warning, the alarm and the tripped switch each pushed on the bench
  ([`FW-17.md`](./bench/FW-17.md)). They push only while `pressure` is at `on`.
  - **Every former Indigo alert** has its equivalent. All were emails; HA pushes, and emails too when that's switched on:

    | Indigo trigger | HA |
    |---|---|
    | Well Pump Max Cycle Alert | `aqualink_pump_long_run` |
    | UV Controller Alarm Active Notify | `aqualink_latched_fault` |
    | UV Controller Power Off | `aqualink_uv_power_off` |
    | Water Main Valve Open Notify | `aqualink_valve_open_closed` |
    | Water Main Valve Closed Notify | `aqualink_valve_open_closed` |
    | Low Water Pressure Notify | `aqualink_alerts`, for `low_pressure` |

    New, with no Indigo equivalent: the rest of `aqualink_alerts`, `pressure_switch_tripped` among them, and `aqualink_offline`.

---

## 7. Phase 2 — Pump, power, and flow, observation only

Activation starts once Phase 1B is stable. The firmware tasks here (FW-13 to FW-17 and FW-24)
are part of the full build and finish before BN-09.

#### [x] FW-33 Foundation for the Phase 2 firmware

- **Depends on:** FW-12, FW-25, FW-32
- **Covers:** FR-M2, FR-C8, contract §6.1 and revision 10's leftovers
- **Work:** Make every edit that FW-13 to FW-17 and FW-24 share, so that each then stays in its own files.
  Split Discovery into one message per group of entities, add an empty module for each task, run the
  analog front end for any of its three features, and freeze what FW-16 reads. No behavior changes while the
  features are `off`.
- **Done when:** native tests hold each Discovery message under 16 KB with the longest device ID and everything
  on, and show that no `uniq_id` was lost or renamed. The valve, UV, latch and warm-reset code is unchanged.
- **Result (2026-12-24):** contract revision 18 and the code are in. Not on hardware yet.
  - **Discovery:** eight messages, 12.2 KB at most, in a 16 KB buffer. It was one of 44.4 KB in a 48 KB
    buffer. Static RAM fell by 31 KB, to 108,124 bytes. All of §6.2's entities are in.
  - **Before it goes on the unit:** the broker's ACL needs `topic write homeassistant/device/aqualink/+/config`
    beside the old line. HA's move of the entities is read from its source and not tried: check on the first run
    that every entity comes back with its name and history. The way back to `70ac761` is in contract §6.1a.
  - **Slots:** `comms/droplet`, `sensors/pump`, `sensors/temperature`, `sensors/power`, `logic/leaks` and
    `storage/capture`, each with its view, topic, entities, `show` command and test folder. Each header says when
    `Controller` calls it. Every value reads unknown until its task ships.
  - **For FW-13:** the subscription and its queue in `app/tasks.cpp` are still to add. The broker user needs read
    access to the Droplet's topics.
  - **For FW-14:** `Controller::pumpOn()` moves to the CT by itself once `pump` is `on` and the view's
    `source` is `Ct`.
  - **For FW-15:** the slot is inert. Nothing calls `requestMainsLoss()`.
  - **For FW-16:** home and away are known only to `comms/away`, and have to be brought to the logic task.

#### [x] FW-13 Droplet ingest

- **Depends on:** FW-07, FW-25, FW-33
- **Covers:** FR-FL1 to FR-FL5, FR-FC1, FR-FC2
- **Work:** `comms/droplet.cpp`: parse `state` and `health`, derive flow from
  `volume ÷ interval`, apply the deadband, track freshness, and produce the per-interval ΔP
  mean and the qualifying-sample flag. Pull a day of real payloads from HA recorder history
  (`ha-prod`) as fixtures.
- **Panel reminder (Jeff, 2026-12-22):** end "Open the ball valve" (FR-UI4) when the Droplet shows flow after
  the valve opens, since that means the ball valve is open. Keep the 5 minutes as the fallback.
- **Done when:** native tests pass on the fixtures, including FR-FL3's 4.91 → 0.00 L/min
  case and negative idle deltas.
- **Result (2026-12-24):** built, with host tests on made-up payloads of Droplet's shapes. Not on hardware yet.
  - **Broker access:** the ACL in `mc-home-assistant` already has `topic read droplet-49B0/#`. Check the live one
    before it's switched on. Another prefix needs its own line there.
  - **Topic prefix:** a local setting, default `droplet-49B0`, set with the console's `droplet prefix <prefix> confirm`.
    A change takes effect within 2 s, without a reboot, and Droplet starts again from unknown. NVS record 108.
  - **Subscribed only while `droplet` measures.** The first message after a start, a reconnect, a lapse of
    freshness or an unreadable message gives no flow, because nothing says when its volume began.
  - **FR-FC2's stability rule:** throughout the interval, P1 and P2 each move at 0.5 psi/s or less and ΔP at
    0.1 psi/s or less, over the FR-P5 window. DP-05's `observe` data should show that steady draws qualify.
  - **`interval.flow_gpm` has no deadband applied,** so a night of idle data can set it. `droplet.flow_gpm` has.
  - **Panel reminder:** ends only with `droplet` at `on`, at the first flow in an interval that began after the
    valve opened. The 5 minutes stay as the fallback.
  - **Known limit:** a message that the network delays gives one interval a wrong flow, and it can qualify.
    Droplet's payload has no timestamp to correct it with.

#### [x] FW-14 Pump analytics

- **Depends on:** FW-04, FW-12, FW-25, FW-33
- **Covers:** FR-WP1 to FR-WP11
- **Work:** `sensors/pump.cpp` and the pump rules in `diagnostics.cpp`, including FR-WP4's
  control-box trend. Scale AI4 with a
  configurable gain, default 0.473 V per amp (FR-WP1, BN-07). On/off from AI4 with
  hysteresis, per-cycle records, rolling stats, start-transient capture with a learned
  baseline, short-cycle, dry-run, overload, and CT plausibility. All alerts log-only. Keep
  the DI 4 cross-check alongside.
- **Done when:** native tests run synthetic current traces through each rule, including a
  dead CT during a pressure rise.
- **Result (2026-12-24):** built, with host tests on synthetic traces. Not on hardware yet.
  - **CT gain:** a local setting, 0.473 V per amp by default, set with the console's `pump gain <v_per_a> confirm`
    (0.30 to 0.70). NVS record 109. A change drops the cycle in progress and rescales the learned currents. After a
    new CT, reset both pump baselines as well. The bench data reset keeps the gain.
  - **Before `pump` goes to `on`:** set `pump_on_a` and `pump_off_a` in `observe`, where `current_a` reads without
    them. With `pump` at `on` and no thresholds, `pump_on` is unknown and FR-P9's tripped state isn't detected.
    `pump_off_a` has to be below `dry_run_pct` of the normal current, or a dry run reads as a stop.
  - **Baseline:** the mean of the first 10 healthy cycles. Until then only a repeated or steadily lengthening
    surge, a long run, short cycling and a CT fault can alert.
  - **Trend rule:** over 10 starts the surge never gets shorter, and gets longer at 3 of them or more.
  - **Short cycle:** counted over the last hour, whatever the draw. The mean run needs 3 cycles in that hour.
  - **`cycles_today`** turns over at midnight US Eastern, daylight saving included. It's a constant, not a setting.
  - **A dead CT is forgotten at a restart** until P1 next rises without current.
  - **Rolling figures start again at a boot:** `cycles_per_h` needs 50 minutes and `duty_pct` an hour.

#### [x] FW-15 Power and UPS

- **Depends on:** FW-03, FW-06, FW-25, FW-33
- **Covers:** FR-PW1 to FR-PW7
- **SAFETY-CRITICAL:** the mains-loss shutdown closes the valve and cuts UV, and its recovery
  restores them. Reviewed before merge, as for FW-03. It acts only with `mains` at `on`.
- **Work:** `sensors/power.cpp`. Mains sense on DI 3, generator-failure alert, mains-loss shutdown,
  restore recovery blocked by any safety latch, ride-through timing, enclosure temperature
  (reported only; the freeze alert is FW-24's), VIN.
- **Done when:** native tests cover a normal transfer, a generator failure, a mains-loss shutdown,
  recovery with and without a latch in both control modes, and that `off` and `observe` never
  move a relay. `state/power` is in HA.
- **Result (2026-12-24):** built, with host tests of the whole valve path. Not on hardware yet.
  - **An outage** ends once DI 3 has read present for 10 s without a break. Shorter returns pause the time absent
    and don't clear it, so flapping can't put off the shutdown. An unknown DI 3 changes nothing.
  - **The shutdown** holds until the outage ends or `mains` leaves `on`. It's saved in flash, so a reset doesn't end it
    either. A reset before it fires starts the delay again.
  - **`observe` to `on` with mains already out past the delay** closes the valve and cuts UV at the next tick. Check that
    `mains` reads present first. From `off` it waits the whole delay.
  - **With a fault latched,** UV comes back in `auto` and the valve stays closed until the panel clears it.
  - **Ride-through** counts only an outage whose start was seen and that had no unknown spell.
  - **For BN-09 step 4:** UV returns only after `uv_min_off_s`. The LM75 and INA226 readings need a look too: the
    host can't show a failed read.

#### [x] FW-16 Leak and anomaly detection

- **Depends on:** FW-09, FW-13, FW-14
- **Covers:** FR-D1 to FR-D5
- **Work:** Unmetered-draw state with hydrant suppression and escalation, passive decay while
  home, and the away decay test with its baseline. Unknown, not true, while Droplet is stale.
- **Done when:** native tests cover hydrant use, a stale Droplet, a quiet-window draw, and
  decay above baseline.
- **Result (2026-12-24):** built, with host tests on synthetic inputs. Not on hardware yet. The rules are in the
  header of `logic/leaks.h`.
  - **Night refills alerted** at first: any unmetered draw from 01:00 to 06:00 did, and the pump topping up the tank after
    someone has used water counts as one. FW-17 added the 5-minute limit in FR-D3. The alert is log-only.
  - **A draw is confirmed by the next Droplet message** after `unmetered_debounce_s`, so it can take 45 s to show.
  - **Away test:** one per shutdown, up to 24 hours. It starts 5 minutes after the system is off with the pump off,
    if HA says `away` by then or later. A result needs 30 minutes, or a fall of 5 psi.
  - **Away baseline:** the first test of 30 minutes or more after a reset, unless the tank ran empty. A later test
    is exceeded at 2 psi below what the baseline rate explains.
  - **Passive decay** needs `decay_rate_psi_min`, which has no default. A draw below `flow_deadband_gpm` also lowers
    the pressure, so set the limit above what that does to the tank.
  - **A restart** ends the hydrant toggle, the draw's timer and the away test. The away test's result is kept.

#### [x] FW-17 High-rate capture, commissioning support

- **Depends on:** FW-08, FW-11, FW-16
- **Covers:** FR-DX3, FR-C4, FR-D2 (hydrant expiry)
- **Work:** Bounded high-rate capture on command, to the flash `storage` partition and
  downloadable over WiFi (FR-DX3). Hooks for the commissioning sequence:
  running-current profile, drawdown baseline, decay baseline. The remaining §8.1 topics and
  commands. The guided away sequences are HA's (HA-08).
- **Done when:** a capture and each commissioning hook run on the bench with sim inputs.
- **Result (2026-12-24):** built and tested natively. On the bench, captures and the pump and drawdown hooks pass
  ([`FW-17.md`](./bench/FW-17.md)), and on 2026-12-25 the capture cut by a power loss and the decay hook.
  - Console: `capture start [<s>]`, `stop`, `list`, `get <id>` and `delete <id>|all confirm`. The window is 300 s
    unless given (5 to 1800 s), and nine of 300 s fit. `firmware/scripts/capture_get.py` saves one as CSV.
  - A start is refused while another capture runs or is being saved, and when its window doesn't fit.
    Nothing old is overwritten. A power cut keeps all but about the last second, listed as `cut`.
  - `commission pump|drawdown|decay` says what each hook has recorded, and `start confirm` records it afresh.
    `K` and `n` wait for Phase 3.
  - `filter_replaced` starts the ΔP offset's median again. `pump_trend_n` and `unmetered_quiet_s` are
    settings with HA entities.
  - The capture buffer is 6,400 bytes of static RAM and lasts 12.8 s. Flash work waits for an interlock test.
  - **Bench:** a capture from start to download with no dropped frames, and one cut by a power loss. Each
    hook with simulated inputs. `memory show` and `storage status` during a capture.

#### [ ] HA-08 Guided away shutdown and return (optional)

- **Depends on:** HA-01, FW-16 (away decay result), FW-27. **Gates nothing** (Jeff, 2026-12-28; it was due before DP-02)
- **Why it can wait:** it only adds prompts. The panel and HA already turn the system off with the interlock test, and the
  controller runs the decay test itself. Until it's built, close the ball valve and switch the pump breaker by hand, as today.
- **Covers:** FR-HA3, FR-HA4
- **Work:** HA scripts that walk through shutdown (prompt to close the ball valve, system off, show the
  interlock test result, prompt for the pump breaker) and return (breaker confirmed, system on, wait
  for the valve to open, prompt to open the ball valve), each step confirmed in HA, using only
  `cmd/system`. Return presents the away decay
  result. Works in both control modes.
- **Done when:** a full away-and-return runs and shows the decay result, and a rejected command stops
  the sequence with its reason. After cutover this turns the house water off, so pick a time for it.

#### [x] HA-10 Dashboard and notifications

- **Depends on:** HA-01 for part 1; FW-27 for part 2. **Finish before DP-02**
- **Covers:** FR-HA11, FR-C1, FR-M2, D37, D40
- **Part 1 done 2026-12-22,** live in HA (`mc-home-assistant` branch `mc-aqualink-ha-10`). HA exposes new
  switches to voice by default, so take any newly enabled spare relay away too.
- **Part 2 live 2026-12-22,** FW-27's `system` switch taken off voice (`mc-home-assistant` branch
  `mc-aqualink-ha-10-part2`). The bench run is in [`bench/HA-10.md`](./bench/HA-10.md). Its last
  checks on the live dashboard were done on 2026-12-23.
- **Work, part 1, any time:**
  - Take the valve, UV and spare relay switches away from HA's voice assistant.
  - Status tab: pressures and their validity, rail, low-pressure state, features, spares, memory.
  - Configuration tab: the 23 controller settings, replacing the out-of-date note about them.
  - One notification level for each alert, replacing the two shared health levels. An alert HA doesn't
    know yet notifies at `Normal`, so a new one is never silent.
  - Mute everything ends by itself after a set time, 4 hours by default. For the soak, pick a longer one.
- **Work, part 2, after FW-27:**
  - Overview: water-system on/off with the ball valve reminder, a status line from `state/system`, pressure, and
    the last interlock test. "Request water" and "UV power" move to a Manual control section in
    Configuration, shown only in `manual`.
  - Configuration: the operating settings, each with a confirmation.
  - Planned changes at their own level, `Low` by default. Uses `planned` in `state/system`.
- **Done when:** every alert in contract §5.4 has a level, a planned shutdown sends nothing, an unplanned one
  notifies, and each control works against the bench unit.

#### [ ] FW-29 Console app

- **Depends on:** FW-27. **Gates nothing**
- **Covers:** FR-DX6
- **Work:** A Python program for the Mac that opens a page in the browser, reachable only from that Mac. It uses the
  existing console, over WiFi or USB, so it works with HA or WiFi down. Status, system control, alerts,
  settings, calibration, logs and firmware update. It never stores the console password in the repo.
- **Done when:** each function works over WiFi and over USB with WiFi off.

#### [x] FW-30 Panel lock

- **Depends on:** FW-27, FW-28. **Gates BN-09.** **Safety path: review before merge, as for FW-03**
- **Covers:** FR-A10, FR-UI4, D37
- **Decided 2026-12-23:** the four decisions in [`Panel-lock-recommendation.md`](./Panel-lock-recommendation.md).
  PRD v0.30 and contract revision 15 have the result.
- **Work:** Replace the automatic panel hold with a lock that's set and removed only at the panel. Change the HA
  package and dashboard with it.
- **Done when:** the tests in section 7 of the recommendation pass on the host and the bench.
- **Built 2026-12-23. All 18 bench steps passed by 2026-12-24** ([`docs/bench/FW-30.md`](./bench/FW-30.md)), the fixes
  from the review included. The HA change is live.
  - **An off just before a warm reset:** the hold used to cover the case where the reset's record was older than the
    off. Now the saved modes win when they say off or closed.
  - **UV waits for the first inputs after boot.** An `on` that came before them started the warm-up count with the
    relay still off.
- **Fixed after the review (2026-12-23), on the bench unit since 2026-12-24.** Failing flash writes are covered only by
  the host tests:
  - **Off, close and lock hold without flash.** With flash writes failing, a warm reset brought back an old `on`, even
    while locked. The reset's record (version 5) now marks an off or a close, and that wins over flash.
  - **A missing modes record** raises `config_reset` if any other record exists. The first boot writes it. A unit from
    firmware that never wrote it is told once.
  - **An off before the inputs settle** is saved, and reaches the reset's record.
  - **Failed saves** raise the new alert `save_failed`, and are retried from 5 s up to every 5 min. HA has
    a level for it (Normal).
  - **The Lock screen** goes by the valve's relay and the countdown.

#### [x] FW-31 Retry of a fault latch that couldn't be saved

- **Depends on:** FW-30. **Gates BN-09.** **Safety path: review before merge, as for FW-03**
- **Covers:** FR-UV7, FR-A6, FR-A8
- **Problem:** found in FW-30's review, and older than it. A safety latch was written to flash once. If that write
  failed, nothing tried again, so a power cut lost the latch, and in `auto` the valve could reopen. A failed write of a
  panel clear brought the latch back after a power cut, however long ago the clear was.
- **Work:** Retry both the way FW-30 retries the modes. Add no way to set or clear a latch.
- **Done when:** the host tests pass for a write that fails and then succeeds, a power cut before and after the retry, a
  failed panel clear and a warm reset in between, and the steps in [`docs/bench/FW-31.md`](./bench/FW-31.md) pass. A
  failing flash can't be made safely on the bench, so the host tests are the main evidence.
- **Built and merged 2026-12-24 (PR 43). Reviewed, with findings that FW-32 fixes.** Passed on the bench with FW-32,
  2026-12-24.
  - **Retries** from 5 s up to every 5 min, at once with a new latch or clear, and before a planned restart. None falls
    inside an interlock test. A latch keeps its first raised time.
  - **`save_failed`** covers latches too, from the third failure in a row. Its reason says which is at stake.
  - **A brownout or another chip reset** that leaves the reset's record readable now restores its latches. They used to
    be dropped there, on the assumption that flash had them.
  - **What's left:** a real power cut before the first successful write still loses a latch, and still brings back a
    cleared one. A warm reset also brings back a clear that flash missed, on purpose.
  - **HA** titles `save_failed` "On/off, lock or fault not saved" since 2026-12-24.

#### [x] FW-32 Fixes from the review of FW-31

- **Depends on:** FW-31. **Gates BN-09.** **Safety path: review before merge, as for FW-03**
- **Covers:** FR-UV7, FR-A8, FR-C2
- **Done when:** the host tests cover each fix, and the steps in [`docs/bench/FW-31.md`](./bench/FW-31.md) pass on this
  firmware. They cover both tasks.
- **Built 2026-12-24. All 10 bench steps passed the same day** ([`docs/bench/FW-31.md`](./bench/FW-31.md)):
  - **A flash read error sets every latch.** It used to read as no latch, older than FW-31, so after a power cut the valve
    could open in `auto`. It's saved at once, because a fault that came later would already count as set. The device
    backend now calls ESP-IDF's NVS directly: Arduino Preferences doesn't tell an error from a missing record.
  - **The other records after a read error:** the modes start off and unlocked, with `config_reset`. The settings take
    defaults, with `config_reset`, and the stored ones are left alone. The latest interlock test reads as never run. The
    lamp's hours and the auto-zero history start again, as they do for a damaged record, with only a log line.
  - **No retry ahead of a valve change,** for the latches, the modes or the interlock test's result, including when a
    command made the change.
  - **`save_failed` notifies again** when its reason changes. The same fault latching again after an unsaved clear now
    reads as a latch, not a clear.
  - **A clear before the inputs settle** reaches the reset's record, so a second warm reset doesn't undo it.
  - **What's left:** if NVS itself has dropped the latch record, it reads as "no such record", so as no latch. The first
    write of a new latch, and the lamp's hourly write, can still come just before the relay.

#### [x] FW-34 MQTT drops as a console session closes

- **Depends on:** FW-07, FW-19. **Off the safety path**
- **Covers:** FR-DX6, contract §1.4
- **When:** Jeff decides whether it goes into the image before BN-09. BN-05 counts link drops, so it's best fixed before then.
- **Work:** Stop the MQTT link from dropping about 0.1 s after a TCP console session closes
  ([`docs/bench/FW-17.md`](./bench/FW-17.md) § Findings).
- **Done when:** the cause is confirmed or ruled out in writing, and the steps in
  [`docs/bench/FW-34.md`](./bench/FW-34.md) pass: drops on the old image, none on the new one.
- **Built 2026-12-25. All bench steps passed the same day** ([`docs/bench/FW-34.md`](./bench/FW-34.md)). On the old image, 250 hang-ups dropped MQTT 16 times.
  On the new one, 1250 caused none, and a stopped broker is still seen as a lost link.
  - **Cause, confirmed from the source and the linked lwIP library:** the console's closed socket leaves `ENOTCONN` in the
    comms task's `errno`. If the broker's data arrives before the next pass, a zero-length `recv()` on the MQTT socket
    succeeds without touching `errno`, and `WiFiClient::connected()` takes the old value for a lost link.
  - **Fix:** `errno` is cleared just before the MQTT client runs. A link that's really lost still sets its own.
  - **Stacks, measured and not changed:** what uses them is in the bench record. Any change waits for Jeff's yes.

#### [x] FW-35 Temperatures on the panel

- **Depends on:** FW-24, FW-28. **Gates BN-09.** **Off the safety path**
- **Covers:** FR-UI1, FR-T2
- **Work:** A Temperature page after Sensors, whose five rows were all in use. Jeff chose a new page over dropping or merging
  rows (2026-12-25). It shows tank, UV chamber and pipe air. The buttons do what they did, and button A has one more stop.
- **Done when:** the host tests cover each probe fault, a filling average and `off`, and the steps in
  [`docs/bench/FW-35.md`](./bench/FW-35.md) pass.
- **Built 2026-12-25. Passed on the bench the same day** ([`docs/bench/FW-35.md`](./bench/FW-35.md)). The same readings went onto the HA
  dashboard's Status tab that day, and the two limits onto its Configuration tab.

#### [x] BN-07 CT loading on AI4

- **Depends on:** BN-06, CCT40-203 received
- **Covers:** §6.2 step 5, RISK-10, Q3
- **Work:** Pass a known current through the CT using a resistive load such as a heater. Read
  the output open-circuit, then landed on AI4.
- **Done when:** the difference is recorded, and the op-amp buffer is ruled out or added.
- **Result (2026-12-18, `docs/bench/BN-07.md`):** landing AI4 costs a fixed 3.4–3.5 % of the CT
  output on clean loads at 1.28 A and 13.70 A, so the op-amp follower is ruled out and FW-14
  corrects it with a configurable gain, starting at 0.473 V per amp. The CT is within 2 % of the clamp
  meter. An earlier 13 % error came from a half-wave heat gun setting.

#### [x] HA-03 Service counters and hydrant toggle

- **Depends on:** HA-01
- **Covers:** FR-HA5, FR-UV5 (HA side), FR-D2
- **When:** test the hydrant toggle against the bench unit, before it moves to the wall.
- **Work:** Gallons and days since filter change and since lamp change, reset by the service
  actions. The hydrant toggle button for the phone app.
- **Done when:** a service action resets the right counters and publishes to `cmd/service`.
- **Result (2026-12-25):** Filter replaced, Lamp replaced and the hydrant toggle passed on the bench
  ([`FW-17.md`](./bench/FW-17.md)). Jeff enters the real filter date under Configuration, Service. The toggle won't be used in practice: HA-11.

#### [ ] HA-11 Hydrant use without a button

- **Depends on:** HA-03, FW-16. **Gates FW-18** for `unmetered_draw`
- **Covers:** FR-D2, FR-D3
- **Why:** (Jeff, 2026-12-25) the Hydrant button is on a dashboard only Jeff can see. Others in the house use the hydrant, and
  nobody will remember to set it first. Without it, an ordinary hose session looks like a leak.
- **Work:** Choose how the controller or HA learns that a draw is the hydrant, then change FR-D2 and FR-D3 to match. Options:
  - **Ask afterwards:** when a draw reaches FR-D3's limit, a push with "It's the hydrant" and "Not us" sets the toggle or
    raises the alert. No hardware. Suggested first.
  - **Sense it:** a flow switch or a valve contact on the hydrant branch, on one of DI 6 to DI 8.
  - **Rules alone:** a longer limit by day, with the night and away rules as they are. Slower to catch a daytime leak.
- **Until then** `unmetered_draw` is log-only, so nothing nags.
- **Done when:** Jeff has chosen, the PRD says how it works, and a hydrant session nobody announced doesn't raise a false alarm.

#### [x] HA-04 Flow-based leak detection (log-only)

- **Depends on:** HA-01
- **Covers:** FR-HA10
- **Work:** Continuous-flow and quiet-window micro-leak detectors, keeping Droplet's own leak
  alerts. Log-only. Use the night of 2026-11-10 to 11-11 from recorder history as the
  first test case; it was normal use, not the flapper leak first assumed (FR-HA10). Droplet
  is already in HA, so this can start any time.
- **Done when:** the detector classifies that historical night correctly.

#### [ ] HA-05 Filter data logging and analytics platform

- **Depends on:** HA-01, FW-13 publishing interval ΔP
- **Covers:** FR-HA6 (collection), D12, D13
- **Work:** Close D13: install pyscript, or pick another fit runner. Log (derived flow,
  interval ΔP) pairs during qualifying samples somewhere that outlives the 31-day recorder.
- **Done when:** pairs are accumulating, and D12 and D13 are closed in the PRD.

#### [ ] HA-06 Drawdown, system curve, power trending

- **Depends on:** HA-01, FW-14, FW-15
- **Covers:** FR-HA9, FR-HA11, FR-PW3, FR-PW6 (trend display)
- **Work:** Tank drawdown per cycle, valid only without unmetered draw. Draw versus pressure
  sag. Ride-through trend. Correlate mains loss with other modules to tell a utility outage
  from a generator failure.
- **Done when:** each appears on the dashboard with live data.

#### [ ] DP-05 Phase 2 activation

- **Depends on:** DP-04
- **Covers:** PRD §12 Phase 2
- **Work:** Nothing to install or flash: the CT and mains-sense adapter went in at DP-02 and have
  been in `observe`. One feature at a time, a few days apart:
  1. **`pump`:** set `pump_on_a` and `pump_off_a` from the observed running current, check AI4
     against a clamp meter (FR-WP1), and compare on/off with DI 4. Then `on`.
  2. **`droplet`:** check derived flow against the Droplet app. Then `on`.
  3. **`mains`, last:** check from the observed history that generator transfers finish inside
     `mains_loss_delay_s`. Then `on`. **From here a long mains loss closes the valve and turns
     UV off.**
- **Done when:** pump cycles, mains state, and unmetered draw are live in HA, and the analytics
  alerts are still log-only.

#### [x] FW-24 Water temperature

- **Depends on:** FW-12, FW-25, FW-33. The probes aren't needed for the firmware or the soak
- **Covers:** §5.11, FR-T1 to FR-T4, FR-C7, D33; contract revision 10 (`state/temperature`)
- **Work:** `sensors/temperature.cpp`, Arduino-free: ratio to AI3, thermistor conversion
  less the 1 kΩ series resistor, averaging, open and short detection, calibration per channel. The alerts, topic, Discovery
  entities and a console calibration command. No new driver: the Modbus poll already reads
  AI6–AI8. The `temperature` feature stays `off` until DP-08. Bring the alert catalog in
  `logic/alerts` and the config keys up to contract revision 10 (`freeze_risk`, `uv_chamber_hot`,
  `temp_probe`, `uv_chamber_high_f`).
- **Input board (PRD §6.2), and the bench stand-ins:**
  - **Divider:** per channel, R1 1 kΩ from 5 V to the probe, R2 10 kΩ from AIN+ to 0 V, C1 100 nF
    across AIN+ and AIN−, and an empty position for C2. It's permanent and stays when the real
    probe is fitted. Use 1 % resistors: measure each with a DMM, label it with its channel, and
    enter R1 and R2 as that channel's starting constants. FR-C7 refines R2.
  - **Fault levels:** 0 V is an open probe or a lead shorted to ground. R2 / (R1 + R2), about 0.91
    of the rail, is a shorted probe, so don't test for a reading at the rail.
  - **Probe stand-in:** one per channel in place of the thermistor, for the bench only. 10 kΩ
    reads as 77 °F and about 33 kΩ as about 32 °F with a β 3950 probe.
- **Probes:** generic 10 kΩ NTC, β 3950, in a 5 × 25 mm stainless can on 2 m leads, in hand
  2026-12-24 (PRD §13.1). Convert with the β equation: 10 kΩ at 25 °C, β 3950. There's no
  datasheet, and generic 3950 tables differ from the equation by about 1 °F at freezing, which the
  FR-C7 ice-bath point corrects. Before use, check that each reads about 10 kΩ at 77 °F and is open circuit from both leads to its metal sleeve.
- **Done when:** native tests cover the conversion, each probe fault, a bad rail and each alert,
  and on the bench fixed resistors on AI6–AI8 read as the temperatures they stand for.
- **Result** (2026-12-24): firmware in, tested on the host. **Bench (2026-12-25):** passed with the real input board, in
  [`Temp-input-board-review.md`](./Temp-input-board-review.md) §5 and §6. The three probes are fitted on the bench unit.
  - **Don't enter the measured 10 kΩ value as R2,** as the work above says. The Waveshare's input resistance, about 42 kΩ, is in parallel
    with it, and the probes then read about 7 °F low. Enter the effective R2, about 8.1 kΩ, from a known resistor in place of the probe.
  - Readings average 10 s. A probe fault takes 1 s to set and 1 s of good readings to end. Open is a
    ratio below 0.01, short a thermistor below 300 Ω.
  - Alerts start after 30 s and end after 60 s, 2 °F past the threshold. An unknown reading leaves them.
  - Calibration: `cal tank|uv_chamber|pipe_air <r1> <r2> [<offset °F>] confirm`. `temperature show`
    gives the R2 that would read 32 °F, for the ice bath.

#### [ ] DP-08 Temperature probes in place

- **Depends on:** FW-24, DP-04
- **Covers:** FR-T1, FR-T3
- **Work:** A written step list first. Calibrate each probe in ice water and at one warm point, to
  within ±2 °F of a reference (FR-C7). Mount the tank and UV chamber probes with thermal paste, a
  clamp or tape, and foam; put the third beside the most exposed pipe. Land the probes on
  AI6–AI8, where DP-02 fitted the dividers, and set `temperature` to `on`. Confirm P1 and P2
  haven't moved. The three temperatures are on the HA dashboard (2026-12-25); check that the freeze
  notification arrives. After a few weeks, set `uv_chamber_high_f` from the readings.
- **Done when:** all three read plausibly in HA and the freeze alert fires in a test with
  `freeze_f` raised.

#### [ ] DP-06 Commissioning sequence

- **Depends on:** DP-05, HA-05
- **Covers:** FR-C4, FR-C6, FR-FL4, FR-HA7, Q7, Q8
- **Work:** Droplet container test at low and high flow. Set the deadband from a night of idle
  data. Step flow rates with clean cartridges to measure `n` and the starting `K`. Record
  the pump running current and start profile, the tank drawdown baseline (against Amtrol's
  figure), and the away decay baseline. Cross-check the CT against DI 4, then free DI 4.
- **Done when:** every FR-C4 item is recorded in `docs/commissioning/`, and DOC-01 has folded
  the answers into the PRD.

---

## 8. Phase 3 — Analytics enabled

#### [ ] HA-07 Filter fit and service life

- **Depends on:** HA-05, DP-06 (`n`)
- **Covers:** FR-HA6 to FR-HA8
- **Work:** The scheduled fit for `K`, normalized ΔP at 3 gpm, and both service-life limits.
  Can run log-only from Phase 2 onward.
- **Done when:** normalized ΔP trends on the dashboard across at least one cartridge change.

#### [ ] DP-07 Threshold tuning review

- **Depends on:** about 6 months of Phase 2 data
- **Covers:** RISK-6, FR-WP4
- **Work:** Review the logged analytics against what actually happened, and set alert
  thresholds for filter, drawdown, leak, and control-box degradation from the data.
- **Done when:** the thresholds are in the PRD and the NVS defaults.

#### [ ] FW-18 Enable alerting

- **Depends on:** DP-07, and HA-11 for `unmetered_draw`
- **Covers:** PRD §12 Phase 3
- **Work:** Turn off log-only on the tuned alerts, with FW-25's setting on the device and in HA
  (HA-04, HA-06, HA-07). No new firmware is expected: FW-14 includes the control-box
  degradation alert (FR-WP4).
- **Done when:** each alert has fired once in a controlled test, or has a recorded reason
  why it can't.

### Optional Phase 3 tasks

Each becomes its own task when chosen: the fast pump-current path (§6.4, needs the
120 V breaker moved off GPIO.EXT); an energy meter on RS485 (Option B); UPS telemetry through
NUT; WellLink correlation in HA; leak sensors on DI 6–8.

---

## 9. PRD maintenance

#### [ ] DOC-01 Fold bench and site results into the PRD

- **Depends on:** run after BN-05, after DP-04, and after DP-06
- **Covers:** §17 open questions, §14, §15, §16
- **Work:** Answer open questions from the records, close or revise decisions, retire risks
  that testing closed, and complete the license table.
- **Done when:** the PRD has no open question the bench or site work could answer.

---

## 10. Task index

**Build** marks the work that finishes before cutover (D34), whichever section describes it.

| Phase | Task | Title | Needs |
|---|---|---|---|
| 0 | BN-00 | Remaining parts | — |
| 0 | IF-01 | MQTT and interface contract | — |
| 0 | IF-02 | Service access, SD, OTA | Done |
| 0 | FW-01 | Repo scaffold | — |
| 1A | FW-02 | Config and NVS | — |
| 1A | FW-03 | UV and valve interlock | — |
| 1A | FW-04 | Alerts and roll-up | — |
| 1A | FW-05 | Board additions | Bench |
| 1A | FW-06 | Task integration, sim mode | Bench |
| 1A | FW-07 | MQTT, Phase 1A subset | Bench |
| 1A | FW-08 | Local UI | Bench |
| 1A | FW-19 | OTA and TCP console (gates DP-02) | Bench |
| 1A | FW-21 | UV lamp hours and lamp age | — |
| 1A | FW-22 | Valve minimum open and closed times | — |
| 1A | FW-23 | Relay state through a warm reset | Bench (BN-08) |
| 1A | BN-01 | Bench build and bring-up | Bench |
| 1A | BN-02 | Relay state through reset | Bench |
| 1A | BN-03 | Input dropout | Bench |
| 1A | BN-04 | Valve branch and interlock, Viqua switch | Bench |
| Build | FW-26 | Spare relays K2–K4 and inputs DI 6–8 | Bench |
| Build | FW-27 | Water-system control, interlock test | Bench |
| Build | FW-28 | Panel screens | Bench |
| — | FW-29 | Console app | Bench |
| Build | FW-30 | Panel lock | Bench |
| Build | FW-31 | Retry of an unsaved fault latch | Bench |
| Build | FW-32 | Fixes from FW-31's review | Bench |
| Build | FW-33 | Foundation for the Phase 2 firmware | Host tests; bench before FW-13 to FW-17 are flashed |
| Build | FW-34 | MQTT drops as a console session closes | Bench |
| Build | FW-35 | Temperatures on the panel | Bench |
| Build | BN-09 | Full-build bench test | Bench |
| Build | HA-09 | Bench activity driver (gates BN-05) | Bench |
| Build | BN-05 | Release soak (gates DP-02) | Bench |
| 1A | BN-08 | Held relays through a warm reset | Bench |
| 1A | HA-01 | Package, valve/UV dashboard, alerts | — |
| 1A | DP-01 | As-is record, valve current, rollback | Site |
| 1A | DP-02 | Cutover: all wiring, valve and UV live | Site |
| 1A | DP-03 | Stabilization | Site |
| Build | FW-09 | Pressure pipeline | — |
| 1A | FW-10 | Modbus and Waveshare (gates DP-02) | Bench |
| 1B | FW-11 | Storage, logging, time | Bench |
| Build | FW-12 | Pressure integration | Bench |
| 1A | BN-06 | Waveshare and transducer bench (gates DP-02) | Bench |
| 1B | DP-04 | Pressure calibration and activation | Site |
| Build | HA-02 | Pressure dashboard, low-pressure alert | Bench |
| Build | FW-13 | Droplet ingest | — |
| Build | FW-14 | Pump analytics | — |
| Build | FW-15 | Power and UPS | — |
| Build | FW-16 | Leak and anomaly | — |
| Build | FW-17 | Capture, commissioning hooks | Bench |
| Build | FW-24 | Water temperature | Bench |
| Build | FW-25 | Feature activation, `cmd/config`, telemetry (first) | Bench |
| 2 | BN-07 | CT loading | CCT40 |
| 2 | HA-03 | Service counters, hydrant | — |
| 2 | HA-04 | Flow leak detection | — |
| 2 | HA-11 | Hydrant use without a button (gates FW-18) | — |
| 2 | HA-05 | Filter logging, D13 | — |
| 2 | HA-06 | Drawdown and trending | — |
| Build | HA-10 | Dashboard and notifications (before DP-02) | Bench |
| — | HA-08 | Guided away shutdown and return (optional, gates nothing) | Site |
| 2 | DP-05 | Phase 2 activation | Site |
| 2 | DP-08 | Temperature probes in place | Site |
| 2 | DP-06 | Commissioning sequence | Site |
| 3 | HA-07 | Filter fit, service life | — |
| 3 | DP-07 | Threshold tuning | — |
| 3 | FW-18 | Enable alerting | — |
| — | DOC-01 | PRD updates from results | — |

# AquaLink — Implementation plan

**Date:** 2026-12-06
**Implements:** [PRD v0.6](./AquaLink-PRD.md)
**Status:** Draft

This plan breaks the PRD into tasks that each fit one working session. A session ends in
one branch and one PR, or for bench and deployment work, one recorded result. Requirement
IDs (FR-…, RISK-…, Q…) refer to the PRD.

## 1. Priorities and constraints

**The valve is the critical path.** The motorized valve, with the Viqua contact in series,
is the only fail-safe between a failed UV lamp or controller and the house. The manual gate
valves in series don't act on their own. Pressure, pump, and flow data are information only.
So the first goal is AquaLink driving the valve and the Viqua reliably, and everything else
follows once that's stable.

**The existing system keeps running until AquaLink replaces each part.** Today two Z-Wave
I/O devices and a Z-Wave switch, run from Indigo, do this job. They retire in stages:

| Stage | AquaLink takes over | Retired |
|---|---|---|
| Phase 1A | Viqua AC power, valve relay, valve and UV sensing, latched faults, panel clear | Zen17, Z-Wave switch, and the Indigo valve and UV scripts |
| Phase 1B | P1, P2, low-pressure warning | Mimo2+ and the remaining Indigo scripts for this subsystem |
| Phase 2 | Pump current, mains sense, Droplet analytics | Legacy pump current switch, after cross-checking |

**What's on hand and where it is.**

- Every component is in hand except the Dwyer CCT40-203.
- The panel schematic has been reviewed. The bench build is next.
- **Installed and staying in place:** both MIPAN transducers (sampled today by the Mimo2+),
  the U.S. Solid valve (2 years in service), the Viqua D4+, and the Droplet (running in HA).
- **Pressure can only be tested on the live water system** unless a spare MIPAN is bought
  for the bench (BN-00). Without one, Waveshare bench work uses a voltage source, and the
  transducer loading and rail noise tests (§6.2 steps 4 and 6) run in place at Phase 1B.
- **The valve can't be bench-tested.** The bench uses a dummy load. Valve inrush is measured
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
Phase 1A — valve and UV (critical)
  IF-01 ─► FW-01 ─┬─► FW-02, FW-03, FW-04 (pure logic) ─┐
                  └─► FW-05 (board) ────────────────────┼─► FW-06 integration ─► FW-07, FW-08
  BN-01 bench build ─► BN-02, BN-03, BN-04 ─────────────┘                          │
  DP-01 as-is record, inrush, rollback ─────────────────────────────────────────┐  │
  HA-01 valve/UV dashboard and alerts ──────────────────────────────────────────┤  │
                                                         BN-05 soak ◄───────────┴──┘
                                                              ▼
                                               DP-02 cutover ─► DP-03 stabilize

Phase 1B — pressure (retires Mimo2+)
  FW-09..FW-12, BN-06 (voltage source) ─► DP-04 pressure cutover in place ─► HA-02

Phase 2 — pump, power, flow (observation)      Phase 3 — alerting from tuned analytics
```

Phase 1B firmware (FW-09 to FW-12) has no dependency on Phase 1A hardware and can be written
in parallel. Nothing in it may delay Phase 1A.

### What can run in parallel

- After FW-01: FW-02, FW-03 and FW-04 are separate modules. FW-03 uses FW-04's alert
  interface, so define that header in IF-01 or land FW-04 first.
- BN-01 (bench build) and DP-01 (site records) need no firmware beyond FW-01.
- HA-01 needs only IF-01.
- Phase 1B pure logic (FW-09, FW-10) can start any time after FW-01.

---

## 4. Phase 0 — Foundation

### [ ] BN-00 Remaining parts

- **Depends on:** nothing
- **Covers:** Q2, D23
- **Work:** Check the CCT40-203's response time on Dwyer's own datasheet, and decide
  solid-core or split-core from how the pump feed can be routed, before it ships or on
  arrival. **Decide whether to buy a spare MIPAN** (MIPAN2XX100PSAAX). It moves §6.2 steps 4
  and 6 to the bench ahead of Phase 1B, and gives a ready replacement for an installed
  transducer. Confirm a reference pressure gauge is available for FR-C3.
- **Done when:** the CCT40 variant is confirmed and the spare-MIPAN decision is recorded.

### [ ] IF-01 MQTT and module interface contract

- **Depends on:** nothing
- **Covers:** §8.1, §8.2, FR-M1 to FR-M4, FR-D6, FR-D7
- **Work:** Write `docs/mqtt-contract.md`: every topic, its JSON fields, units, retain flag,
  and cadence; command payloads and their validation ranges; the Discovery entity list.
  Define the alert record (ID, severity, latched, safety or informational, timestamp,
  reason) once. **Mark which topics and entities Phase 1A needs** (`status`, `state/uv`,
  `state/valve`, `state/health`, `cmd/uv`, `cmd/valve`, `cmd/away`), so FW-07 and HA-01 can
  ship that subset first.
- **Done when:** the contract covers every topic in §8.1 and marks the Phase 1A subset.

### [ ] FW-01 Repo scaffold and GateLink board layer

- **Depends on:** nothing
- **Covers:** §4.5, §7.1, FR-DX4, FR-DX5
- **Work:** Create `firmware/` as a PlatformIO project with the pinned toolchain
  (`espressif32@6.13.0`, `M5StamPLC@1.2.0`, `M5Unified@0.2.20`, `M5GFX@0.2.27`,
  `ARDUINO_USB_CDC_ON_BOOT=1`). Copy GateLink's `board_stamplc.*` and its `env:native` seam,
  and record the source commit and MIT notice. Lay out the §7.1 directories with stubs. Add
  structured logging. Add a GitHub Actions workflow that builds `env:stamplc` and runs
  `env:native` tests.
- **Done when:** both environments build in CI, and a placeholder native test passes.

---

## 5. Phase 1A — Valve and UV cutover (critical path)

Goal: AquaLink drives the valve and the Viqua with the full interlock, and the Zen17, the
Z-Wave switch, and their Indigo scripts are gone. The Mimo2+ keeps reporting pressure
through Indigo until Phase 1B.

### Firmware

#### [ ] FW-02 Config and NVS store

- **Depends on:** FW-01
- **Covers:** FR-C1, FR-C2, FR-UV7 (persistence), §7.4
- **Work:** Config schema with compile-time defaults, a version number, and migration or
  reset-with-warning. Range-checked setters. Latched-fault persistence that survives reboot.
  Throttled commits. A monotonic time source kept apart from wall-clock time. Leave room for
  the multi-point calibration table that FW-09 adds. Native tests use a fake NVS backend.
- **Done when:** native tests cover defaults, migration, out-of-range rejection, and latch
  round-trip.

#### [ ] FW-03 UV and valve interlock state machine

- **Depends on:** FW-01, FW-02, FW-04 (alert interface)
- **Covers:** FR-UV3 to FR-UV8, FR-V3 to FR-V8, FR-A6, R-LEGACY-3
- **Work:** `logic/interlock.cpp` as a pure state machine driven by DI 1, DI 2 and DI 5,
  commands, and time. UV warm-up and timeout, minimum on- and off-time, the latched UV fault,
  UV-sense plausibility, valve states and travel time, valve modes with no force-open,
  transition dwell, the valve circuit fault, and valve-branch loss with its suppression of
  FR-V7 and FR-UV8. Boot always starts closed. Only a panel input clears a safety latch.
- **Done when:** native tests cover every fault, every exclusion (UV off, warming), branch
  loss, reboot with a stored latch, and the rule that no MQTT command clears a safety latch.
  This is the safety core: tests are exhaustive and reviewed before merge. Split into two
  sessions (UV, then valve and branch) if one runs long.

#### [ ] FW-04 Alerts and health roll-up

- **Depends on:** FW-01, IF-01
- **Covers:** FR-D6, FR-D7, FR-UI2 (trigger)
- **Work:** Alert registry: latched with timestamps, individually acknowledgeable,
  rate-limited, and flagged safety (panel clear only) or informational (HA can ack). Roll-up
  to `ok`, `attention`, or `fault` with a reason. A log-only flag per alert, for Phase 2.
- **Done when:** native tests cover latching, ack rules by class, rate limiting, and roll-up.

#### [ ] FW-05 Board additions: AC relay, relays-off-first, inputs, watchdog

- **Depends on:** FW-01
- **Covers:** FR-A4, FR-A7, FR-DI3, FR-UV1, §7.2 I²C ownership
- **Work:** Driver for the AC module's PI4IOE5V6408 at 0x44 (`REL_EN` on P2). The first
  statement of `setup()` writes every relay off on both expanders and logs the result. DI
  debounce. Hardware watchdog. The `io` task is the only owner of the internal I²C bus.
- **Done when:** builds, and BN-02 confirms the relays-off write on hardware.

#### [ ] FW-06 Task integration and simulation mode (valve path)

- **Depends on:** FW-02 to FW-05
- **Covers:** §7.2, FR-A1, FR-DX1
- **Work:** `main.cpp` and the five tasks with their queues, with the interlock, alerts and
  board wired together. Modbus is absent in this build. If the legacy pump current switch is
  on the Zen17 (DP-01 finds out), land it on DI 4 here, since the Zen17 leaves at cutover.
  Simulation mode injects DI states so the interlock can be exercised on a bare board.
- **Done when:** on a bare StamPLC in simulation mode, a scripted UV fault latches, holds
  across a reboot, and clears only from the button.

#### [ ] FW-07 MQTT and Discovery, Phase 1A subset

- **Depends on:** FW-06, IF-01
- **Covers:** FR-A3, FR-A5, FR-HA1, FR-HA2, FR-M1 to FR-M3
- **Work:** `comms/mqtt.cpp`, `discovery.cpp`, `commands.cpp` for the IF-01 Phase 1A
  subset. LWT and availability, Discovery under one device, command validation that never
  partially applies, and home/away with the stale-means-home fallback. Built so later
  phases add topics without restructuring. The network never blocks `logic`.
- **Done when:** native tests cover command validation and Discovery JSON, and on the bench
  the device appears in HA with the Phase 1A entities. Safety latches show as read-only.

#### [ ] FW-08 Local UI

- **Depends on:** FW-06
- **Covers:** FR-UI1 to FR-UI4, FR-UV6 (clear path)
- **Work:** Display pages (summary, alerts, network; pressure and pump pages show "not
  connected" until later phases), forced alert page on fault, buzzer config, confirm-guarded
  fault clear, and confirm-guarded panel shutdown and enable that work with the network down.
- **Done when:** every page renders, and the clear and shutdown actions work with Wi-Fi off.

### Bench

Record each result in `docs/bench/<task-id>.md`: setup, method, raw numbers, verdict.

#### [ ] BN-01 Bench build and bring-up

- **Depends on:** FW-01, the reviewed schematic
- **Covers:** §4.4, §6.1, §6.5, RISK-9, RISK-13, RISK-14, Q5
- **Work:** Build the panel on the bench from the schematic, so the bench build becomes the
  installed panel: DIN layout, screw terminals for all external connections, the valve-branch
  fuse, the Grove breakout, the RS485 connector, mains segregation, labels on every terminal.
  Check power connections for shorts before first power. Flash the scaffold and exercise the
  display, buttons, relays, DIs, INA226, LM75, RTC, SD, and the AC relay. Check whether
  GPIO.EXT is usable with the AC module on the bus header.
- **Done when:** continuity and short checks are recorded, every peripheral responds, and
  the GPIO.EXT answer is recorded.

#### [ ] BN-02 Relay state through reset

- **Depends on:** BN-01, FW-05
- **Covers:** RISK-8, Q6, FR-A7
- **Work:** With Relay 1 and the AC relay energized, force a watchdog reset and a panic.
  Check whether each expander holds its outputs, and confirm the relays-off write opens them
  before anything else runs.
- **Done when:** both expanders are characterized and the relays open within a measured time
  after reset. **A failure triggers the D2 fallback review.**

#### [ ] BN-03 Input dropout

- **Depends on:** BN-01
- **Covers:** FR-DI1, FR-DI2, RISK-7, FR-C4 (dropout record)
- **Work:** Drive each input from an adjustable supply with sourcing wiring and record the
  dropout voltage. DI 1, DI 2 and DI 5 gate Phase 1A; do DI 3 (with the chosen mains-sense
  adapter) and DI 4 in the same session.
- **Done when:** every input passes the 2× rule, or the buffering decision is made for all
  inputs together. **A failure triggers the D2 fallback review.**

#### [ ] BN-04 Valve branch with a dummy load

- **Depends on:** BN-01, DP-01 (measured valve current)
- **Covers:** RISK-12, RISK-13, FR-V8
- **Work:** Load the valve branch with a resistive dummy sized to the valve's measured
  running and inrush current. Watch VIN on the INA226 during switching. Short the branch and
  confirm the 750 mA fuse opens without resetting the controller, and that DI 5 drops.
- **Done when:** the fuse value is confirmed or changed, and no brownout is seen.

#### [ ] BN-05 Phase 1A soak and fault injection

- **Depends on:** FW-06 to FW-08, BN-02 to BN-04
- **Covers:** Phase 1A acceptance, FR-A1, FR-A4
- **Work:** Run the bench panel with the dummy valve load and a toggle switch standing in for
  the Viqua contact, for at least 72 hours. Inject faults: open the NC wire, blow the branch
  fuse, hold "not ready" past warm-up, kill Wi-Fi, stop the broker, force a watchdog reset
  with the valve open, and cycle controller power.
- **Done when:** every injected fault produces the PRD's response, and the soak log shows no
  unexpected resets. **This is the gate for DP-02.**

### Home Assistant

#### [ ] HA-01 Package skeleton, valve and UV dashboard, alerts

- **Depends on:** IF-01; live data from FW-07
- **Covers:** FR-HA1, FR-D6, FR-M3, §8.3, RISK-3 mitigation, G7
- **Work:** Create `packages/mc_aqualink_package.yaml`. Publish home/away to `cmd/away`
  (retained) from HA's existing presence source. Dashboard for valve, UV and health.
  Notifications driven by the roll-up, with a distinct, prompt alert for a latched UV fault,
  since it means no water until someone visits the panel. List the Indigo alerts tied to the
  Zen17 and Z-Wave switch and confirm each has a replacement.
- **Done when:** every Indigo valve and UV alert has an HA equivalent, checked off in the PR.

### Site

#### [ ] DP-01 As-is record, valve current, rollback procedure

- **Depends on:** nothing
- **Covers:** FR-MG1, Q4
- **Work:** Photograph and diagram the current wiring of the Zen17, Z-Wave switch, Mimo2+,
  Viqua, valve, and their 12 V and 5 V supplies. Record which device carries the legacy pump
  current switch. List the Indigo scripts for this subsystem and which device each uses.
  **Measure the valve's inrush and travel current on its existing 12 V supply** with a clamp
  meter or an inline meter during a normal open. Write `docs/commissioning/rollback.md` for
  both stages: restore the Zen17 and Z-Wave switch (Phase 1A), and restore the Mimo2+
  (Phase 1B), with hand tools and no firmware.
- **Done when:** the valve current is recorded for BN-04, and the rollback has been read
  through at the panel against the real wiring.

#### [ ] DP-02 Phase 1A cutover

- **Depends on:** BN-05, DP-01, HA-01
- **Covers:** PRD §12 Phase 1A
- **Work:** A written step list first, with the manual gate valves as the isolation for any
  window when the motorized valve is unpowered. Mount the panel. Move the Viqua's AC feed to
  the AC module relay. Rewire the valve's 12 V to the fused branch in the reversed order
  (FR-UV2) and retire the old 12 V valve supply. Land DI 1, DI 2, DI 5 (and DI 4 if the pump
  switch was on the Zen17). Verify each Phase 1A function live, including one real UV fault
  latch and panel clear (cut Viqua power after warm-up). Disable the Indigo valve and UV
  scripts. Remove the Zen17 and the Z-Wave switch. The Mimo2+ stays, still on its own 5 V
  supply.
- **Done when:** the valve opens only with the UV ready, every fault in BN-05 that can be
  safely repeated in place behaves the same, and HA shows the system healthy.

#### [ ] DP-03 Phase 1A stabilization

- **Depends on:** DP-02
- **Covers:** the "stable enough" gate before more of the old system goes
- **Work:** Run for at least 2 weeks, including one UPS or generator event if one happens.
  Review the SD log and HA history for unexpected resets, spurious faults, or missed
  transitions. Fix in firmware and repeat if needed.
- **Done when:** 2 weeks with no unexplained event. Phase 1B site work starts only after this.

---

## 6. Phase 1B — Pressure cutover (retires the Mimo2+)

Goal: P1 and P2 move from the Mimo2+ to the Waveshare and the Grove 5 V, in place, and
Indigo has no part left in this subsystem.

#### [ ] FW-09 Pressure pipeline

- **Depends on:** FW-01, FW-02
- **Covers:** FR-P1 (freshness) to FR-P9, FR-C3
- **Work:** `sensors/pressure.cpp`. Ratiometric conversion against AI3, multi-point
  calibration, sensor-fault and rail-fault validity, rolling statistics, ΔP, auto-zero with
  a rolling median, publish throttling, and the low-pressure warning, alarm, and tripped
  detection. Pump state and Droplet freshness are plain inputs, so the module doesn't depend
  on later phases; with Droplet absent, auto-zero uses the FR-P7 stale-Droplet dwell.
- **Done when:** native tests run synthetic traces through every path, including stale
  Modbus and an out-of-window rail.

#### [ ] FW-10 Modbus master and Waveshare driver

- **Depends on:** FW-01
- **Covers:** FR-P1, §6.2 commissioning configuration, §6.3, FR-DX2
- **Work:** Choose eModbus or ModbusMaster and record the license in PRD §16. FC04 polling of
  `3x0000–0007`, change-based freshness per channel, timeout handling. Commissioning routine
  that writes range codes, baud, and address, and reads the firmware version. Raw register
  output over serial and a gated MQTT topic.
- **Done when:** frame building and freshness pass native tests, and BN-06 reads a live
  module.

#### [ ] FW-11 Storage, logging, and time

- **Depends on:** FW-06
- **Covers:** FR-A2, FR-DX2, FR-DX5, §7.4, D12
- **Work:** SD event log (FAT32), event buffering during MQTT loss with a summary on
  reconnect, RTC with NTP, and the `store` task. Can land during Phase 1A stabilization;
  it's useful for DP-03's review.
- **Done when:** a 30-minute broker outage produces a reconnect summary and no SD log gap.

#### [ ] FW-12 Pressure integration and MQTT

- **Depends on:** FW-09, FW-10, FW-07
- **Covers:** §8.1 `state/pressure`, FR-P8, FR-P9, FR-M4
- **Work:** Add the Modbus poll to the `io` task, pressure to `logic`, and the pressure
  topics, Discovery entities and calibration commands. A firmware build flag or config keeps
  pressure disabled until DP-04, so a missing Waveshare never raises faults on the live
  panel.
- **Done when:** on the bench with BN-06's voltage source, pressure entities appear in HA,
  and the Phase 1A interlock behavior is unchanged (re-run BN-05's fault list briefly).

#### [ ] BN-06 Waveshare bench verification with a voltage source

- **Depends on:** BN-01, FW-10
- **Covers:** §6.2 bench steps 1–3, RISK-1, Q1
- **Work:** Run the commissioning configuration. With a precision voltage source (or a
  divider from a stable 5 V) standing in for the MIPANs and the rail: measure refresh
  behavior per channel, a 10-minute noise floor, and five-point linearity across 0.5–4.5 V.
  If a spare MIPAN was bought, run steps 4 and 6 here too.
- **Done when:** the FR-P1 poll rate is fixed from measured data and the FR-C3 table depth
  is decided.

#### [ ] DP-04 Pressure cutover in place

- **Depends on:** DP-03, FW-12, BN-06
- **Covers:** §6.2 steps 4 and 6 (in place, unless done on the bench), FR-C3, FR-P7,
  RISK-11, D22, Q10
- **Work:** A written step list first.
  1. Check whether the MIPAN cases are tied to their ground pins (Q10).
  2. Move each MIPAN's signal and supply from the Mimo2+ and its 5 V supply to the Waveshare
     and the Grove 5 V breakout. Before moving, read the MIPAN output with a DMM on the old
     wiring, then again landed on the Waveshare (step 4, loading).
  3. Run step 6 (rail noise) in place. Add the RC filter, then the linear regulator, only if
     the ratio noise approaches the 0.5 psi deadband.
  4. Calibrate P1 and P2 against the reference gauge and record the first auto-zero offsets.
  5. Retire the Mimo2+, its 5 V supply, and the remaining Indigo scripts for this subsystem.
- **Done when:** pressures in HA match the reference gauge within the calibrated tolerance,
  D22 is confirmed or revised, and Indigo has no part in the water system.

#### [ ] HA-02 Pressure dashboard and low-pressure alerts

- **Depends on:** HA-01, FW-12
- **Covers:** FR-P9 (HA side), G7
- **Work:** Add pressures and ΔP to the dashboard, and notifications for the low-pressure
  warning and alarm. Replace the Indigo alerts tied to the Mimo2+.
- **Done when:** every remaining Indigo alert for this subsystem has an HA equivalent.

---

## 7. Phase 2 — Pump, power, and flow, observation only

Starts once Phase 1B is stable. The pure-logic tasks (FW-13 to FW-16) can be written any
time after FW-04.

#### [ ] FW-13 Droplet ingest

- **Depends on:** FW-01
- **Covers:** FR-FL1 to FR-FL5, FR-FC1, FR-FC2
- **Work:** `comms/droplet.cpp`: parse `state` and `health`, derive flow from
  `volume ÷ interval`, apply the deadband, track freshness, and produce the per-interval ΔP
  mean and the qualifying-sample flag. Pull a day of real payloads from HA recorder history
  (`ha-prod`) as fixtures.
- **Done when:** native tests pass on the fixtures, including FR-FL3's 4.91 → 0.00 L/min
  case and negative idle deltas.

#### [ ] FW-14 Pump analytics

- **Depends on:** FW-04, FW-06
- **Covers:** FR-WP1 to FR-WP11
- **Work:** `sensors/pump.cpp` and the pump rules in `diagnostics.cpp`. On/off from AI4 with
  hysteresis, per-cycle records, rolling stats, start-transient capture with a learned
  baseline, short-cycle, dry-run, overload, and CT plausibility. All alerts log-only. Keep
  the DI 4 cross-check alongside.
- **Done when:** native tests run synthetic current traces through each rule, including a
  dead CT during a pressure rise.

#### [ ] FW-15 Power and UPS

- **Depends on:** FW-03, FW-06
- **Covers:** FR-PW1 to FR-PW7
- **Work:** `sensors/power.cpp`. Mains sense on DI 3, generator-failure alert, UPS shed,
  restore recovery blocked by any safety latch, ride-through timing, enclosure temperature,
  VIN.
- **Done when:** native tests cover a normal transfer, a generator failure, a shed, and
  recovery with and without a latch.

#### [ ] FW-16 Leak and anomaly detection

- **Depends on:** FW-09, FW-13, FW-14
- **Covers:** FR-D1 to FR-D5
- **Work:** Unmetered-draw state with hydrant suppression and escalation, passive decay while
  home, and the away decay test with its baseline. Unknown, not true, while Droplet is stale.
- **Done when:** native tests cover hydrant use, a stale Droplet, a quiet-window draw, and
  decay above baseline.

#### [ ] FW-17 Guided away sequences, high-rate capture, commissioning support

- **Depends on:** FW-08, FW-11, FW-16
- **Covers:** FR-HA3, FR-HA4, FR-DX3, FR-C4, FR-D2 (hydrant expiry)
- **Work:** Guided away shutdown and return on the panel and over MQTT, each step confirmed.
  Bounded high-rate SD capture on command. Hooks for the commissioning sequence: running-
  current profile, drawdown baseline, decay baseline. The remaining §8.1 topics and commands.
- **Done when:** a full away-and-return runs on the bench with sim inputs and presents the
  decay result.

#### [ ] BN-07 CT loading on AI4

- **Depends on:** BN-06, CCT40-203 received
- **Covers:** §6.2 step 5, RISK-10, Q3
- **Work:** Pass a known current through the CT using a resistive load such as a heater. Read
  the output open-circuit, then landed on AI4.
- **Done when:** the difference is recorded, and the op-amp buffer is ruled out or added.

#### [ ] HA-03 Service counters and hydrant toggle

- **Depends on:** HA-01
- **Covers:** FR-HA5, FR-UV5 (HA side), FR-D2
- **Work:** Gallons and days since filter change and since lamp change, reset by the service
  actions. The hydrant toggle button for the phone app.
- **Done when:** a service action resets the right counters and publishes to `cmd/service`.

#### [ ] HA-04 Flow-based leak detection (log-only)

- **Depends on:** HA-01
- **Covers:** FR-HA10
- **Work:** Continuous-flow and quiet-window micro-leak detectors, keeping Droplet's own leak
  alerts. Log-only. Use the 2026-11-10 to 11-11 toilet-flapper pattern from recorder history
  as the first test case. Droplet is already in HA, so this can start any time.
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

#### [ ] DP-05 Phase 2 install

- **Depends on:** FW-13 to FW-17, BN-07
- **Covers:** PRD §12 Phase 2
- **Work:** Install the CCT40-203 on one hot leg of the pump feed (240 V work: breaker off,
  and an electrician if preferred). Install the mains-sense adapter. Flash Phase 2 firmware.
- **Done when:** pump cycles, mains state, and unmetered draw appear in HA.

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

- **Depends on:** DP-07
- **Covers:** PRD §12 Phase 3
- **Work:** Turn off log-only on the tuned alerts in firmware and HA (HA-04, HA-06, HA-07).
  Add the control-box degradation trend alert (FR-WP4).
- **Done when:** each alert has fired once in a controlled test, or has a recorded reason
  why it can't.

### Optional Phase 3 tasks

Each becomes its own task when chosen: OTA (D11); the fast pump-current path (§6.4, needs a
positive BN-01 GPIO.EXT result); an energy meter on RS485 (Option B); UPS telemetry through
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

| Phase | Task | Title | Needs |
|---|---|---|---|
| 0 | BN-00 | Remaining parts, spare-MIPAN decision | — |
| 0 | IF-01 | MQTT and interface contract | — |
| 0 | FW-01 | Repo scaffold | — |
| 1A | FW-02 | Config and NVS | — |
| 1A | FW-03 | UV and valve interlock | — |
| 1A | FW-04 | Alerts and roll-up | — |
| 1A | FW-05 | Board additions | Bench |
| 1A | FW-06 | Task integration, sim mode | Bench |
| 1A | FW-07 | MQTT, Phase 1A subset | Bench |
| 1A | FW-08 | Local UI | Bench |
| 1A | BN-01 | Bench build and bring-up | Bench |
| 1A | BN-02 | Relay state through reset | Bench |
| 1A | BN-03 | Input dropout | Bench |
| 1A | BN-04 | Valve branch, dummy load | Bench |
| 1A | BN-05 | Soak and fault injection | Bench |
| 1A | HA-01 | Package, valve/UV dashboard, alerts | — |
| 1A | DP-01 | As-is record, valve current, rollback | Site |
| 1A | DP-02 | Phase 1A cutover | Site |
| 1A | DP-03 | Stabilization | Site |
| 1B | FW-09 | Pressure pipeline | — |
| 1B | FW-10 | Modbus and Waveshare | Bench |
| 1B | FW-11 | Storage, logging, time | Bench |
| 1B | FW-12 | Pressure integration | Bench |
| 1B | BN-06 | Waveshare with voltage source | Bench |
| 1B | DP-04 | Pressure cutover in place | Site |
| 1B | HA-02 | Pressure dashboard, alerts | — |
| 2 | FW-13 | Droplet ingest | — |
| 2 | FW-14 | Pump analytics | — |
| 2 | FW-15 | Power and UPS | — |
| 2 | FW-16 | Leak and anomaly | — |
| 2 | FW-17 | Away sequences, capture | Bench |
| 2 | BN-07 | CT loading | CCT40 |
| 2 | HA-03 | Service counters, hydrant | — |
| 2 | HA-04 | Flow leak detection | — |
| 2 | HA-05 | Filter logging, D13 | — |
| 2 | HA-06 | Drawdown and trending | — |
| 2 | DP-05 | Phase 2 install | Site |
| 2 | DP-06 | Commissioning sequence | Site |
| 3 | HA-07 | Filter fit, service life | — |
| 3 | DP-07 | Threshold tuning | — |
| 3 | FW-18 | Enable alerting | — |
| — | DOC-01 | PRD updates from results | — |

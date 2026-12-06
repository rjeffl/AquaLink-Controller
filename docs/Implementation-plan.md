# AquaLink — Implementation plan

**Date:** 2026-12-06
**Implements:** [PRD v0.5](./AquaLink-PRD.md)
**Status:** Draft

This plan breaks the PRD into tasks that each fit one working session. A session ends in
one branch and one PR, or for bench and deployment work, one recorded result. Requirement
IDs (FR-…, RISK-…, Q…) refer to the PRD.

## 1. How to use this plan

- **Task IDs** are stable. Name branches and PRs after them, such as `fw-03-uv-interlock`.
- **Each task lists** what it depends on, what it covers, and what "done" means. A session
  starts by reading the task and the PRD sections it names, and nothing else.
- **Pure logic comes first.** Most firmware is written as Arduino-free modules under
  `env:native` (FR-DX4), so it can be built and tested before the hardware arrives.
- **Bench results feed back into the PRD.** When a bench task settles an open question,
  update the PRD in place and bump its version (task DOC-01).
- **Status** is tracked by ticking the checkbox in each task's heading line in this file.

### Workstreams

| Prefix | Workstream | Where the work lands |
|---|---|---|
| IF | Interface contracts | `docs/` in this repo |
| FW | Firmware | `firmware/` in this repo |
| BN | Bench verification | Results in `docs/bench/` in this repo |
| HA | Home Assistant | `mc-home-assistant` repo: `packages/mc_aqualink_package.yaml`, pyscript |
| DP | Panel build, install, cutover, commissioning | Records in `docs/commissioning/` in this repo |
| DOC | PRD maintenance | `docs/AquaLink-PRD.md` |

**HA work rule.** Edits to the HA share follow `mc-home-assistant`'s rule: run
`scripts/sync-from-ha.sh` and commit before editing files on `/Volumes/config`. The
`ha-prod` MCP server is available for reading state and history.

## 2. Critical path

```
IF-01 ─┬─► FW-01 ─┬─► FW-02..FW-06 (pure logic, parallel) ─┐
       │          └─► FW-07, FW-08 (Modbus, board) ───────┤
       │                                                  ▼
       │   BN-00 (order) ─► BN-01..BN-07 (bench) ─────► FW-09 integration ─► FW-10..FW-12
       │                                                  │
       └─► HA-01, HA-02 (against sim mode) ───────────────┤
                                                          ▼
                       BN-08 bench soak ─► DP-01..DP-04 Phase 1 cutover
                                                          │
                FW-13..FW-16 + HA-03..HA-08 ──► DP-05, DP-06 Phase 2 install + commissioning
                                                          │
                              ~6 months log-only ──► DP-07, FW-17 Phase 3 alerting
```

Hardware lead time sets the pace. Order first (BN-00), then write pure-logic firmware and
the HA skeleton while parts ship.

### What can run in parallel

- After FW-01: FW-02, FW-03, FW-04, FW-05, FW-06 touch separate modules and can each be
  its own session at the same time. FW-03 and FW-04 share the alert interface, so FW-04
  goes first or the two agree on the header from IF-01.
- HA-01 and HA-02 need only the IF-01 contract and can start before any firmware runs.
- Bench tasks BN-03 to BN-07 are independent once BN-01 has the board up.

---

## 3. Phase 0 — Foundation

### [ ] BN-00 Order hardware and settle part questions

- **Depends on:** nothing
- **Covers:** §12 Phase 0, §13, Q2
- **Work:** Confirm the Waveshare SKU is the (B) / 0–10 V variant, and order two. Check
  the CCT40-203's response time on Dwyer's own datasheet, and decide solid-core or
  split-core from how the pump feed can be routed. Order the StamPLC, StamPLC AC,
  enclosure, DIN terminals, 750 mA slow-blow fuse and holder, Grove-to-screw adapter,
  PWR-485 3.96 mm adapter, microSD, mains-sense adapter, and a reference pressure gauge if
  none is on hand.
- **Done when:** orders placed, and the BOM in PRD §13 is marked with what was bought.

### [ ] IF-01 MQTT and module interface contract

- **Depends on:** nothing
- **Covers:** §8.1, §8.2, FR-M1 to FR-M4, FR-D6, FR-D7
- **Work:** Write `docs/mqtt-contract.md`: every topic, its JSON fields, units, retain
  flag, and cadence; command payloads and their validation ranges; the Discovery entity
  list with device class, unit, and entity ID. Define the alert record (ID, severity,
  latched, safety or informational, timestamp, reason) once, since firmware and HA both
  use it.
- **Done when:** the contract covers every `state/*` and `cmd/*` topic in §8.1, and HA-01
  can be written from it alone.

### [ ] FW-01 Repo scaffold and GateLink board layer

- **Depends on:** nothing
- **Covers:** §4.5, §7.1, FR-DX4, FR-DX5
- **Work:** Create `firmware/` as a PlatformIO project with the pinned toolchain
  (`espressif32@6.13.0`, `M5StamPLC@1.2.0`, `M5Unified@0.2.20`, `M5GFX@0.2.27`,
  `ARDUINO_USB_CDC_ON_BOOT=1`). Copy GateLink's `board_stamplc.*` and its `env:native`
  seam, and record the source commit and MIT notice. Lay out the §7.1 directories with
  stubs. Add structured logging with runtime verbosity. Add a GitHub Actions workflow that
  builds `env:stamplc` and runs `env:native` tests.
- **Done when:** both environments build in CI, and one placeholder native test passes.

---

## 4. Phase 1 — Parity cutover

### Firmware: pure logic (no hardware needed)

#### [ ] FW-02 Config and NVS store

- **Depends on:** FW-01
- **Covers:** FR-C1, FR-C2, FR-C3 (table structure), FR-UV7 (persistence API), §7.4
- **Work:** A config schema with compile-time defaults, a version number, and migration or
  reset-with-warning. Range-checked setters. A multi-point calibration table per channel.
  Latched-fault persistence that survives reboot. Throttled commits. A monotonic elapsed-time
  source kept apart from wall-clock time. Native tests use a fake NVS backend.
- **Done when:** native tests cover defaults, migration, out-of-range rejection, and latch
  round-trip.

#### [ ] FW-03 UV and valve interlock state machine

- **Depends on:** FW-01, FW-02, FW-04 (alert interface)
- **Covers:** FR-UV3 to FR-UV8, FR-V3 to FR-V8, FR-A6, R-LEGACY-3
- **Work:** `logic/interlock.cpp` as a pure state machine driven by DI 1, DI 2 and DI 5
  states, commands, and time. UV warm-up and timeout, minimum on- and off-time, the latched
  UV fault, UV-sense plausibility, valve states and travel time, valve modes with no
  force-open, transition dwell, the valve circuit fault, and valve-branch loss with its
  suppression of FR-V7 and FR-UV8. Boot always starts closed. Only a panel input clears a
  safety latch.
- **Done when:** native tests cover every fault, every exclusion (UV off, warming), the
  branch-loss suppression, reboot with a stored latch, and the rule that no MQTT command
  clears a safety latch. This is the safety core, so the tests are exhaustive and reviewed
  before merge. Split into two sessions (UV, then valve and branch) if one runs long.

#### [ ] FW-04 Alerts and health roll-up

- **Depends on:** FW-01, IF-01
- **Covers:** FR-D6, FR-D7, FR-UI2 (trigger)
- **Work:** An alert registry: latched with timestamps, individually acknowledgeable,
  rate-limited, and flagged as safety (panel clear only) or informational (HA can ack). A
  roll-up to `ok`, `attention`, or `fault` with a reason string. A log-only flag per alert,
  used in Phase 2.
- **Done when:** native tests cover latching, ack rules by class, rate limiting, and the
  roll-up.

#### [ ] FW-05 Pressure pipeline

- **Depends on:** FW-01, FW-02
- **Covers:** FR-P1 (freshness) to FR-P9
- **Work:** `sensors/pressure.cpp`. Ratiometric conversion against AI3, calibration,
  sensor-fault and rail-fault validity, rolling statistics, ΔP, zero-flow auto-zero with a
  rolling median, publish throttling, and the low-pressure warning, alarm, and tripped
  detection. Inputs for pump state and Droplet freshness are plain values, so the module
  doesn't depend on FW-06 or FW-13.
- **Done when:** native tests run synthetic traces through every path, including stale
  Modbus and an out-of-window rail.

#### [ ] FW-06 Droplet ingest

- **Depends on:** FW-01
- **Covers:** FR-FL1 to FR-FL5, FR-FC1, FR-FC2
- **Work:** `comms/droplet.cpp` parsing `state` and `health`, deriving flow from
  `volume ÷ interval`, applying the deadband, tracking freshness, and producing the
  per-interval ΔP mean and the qualifying-sample flag. Pull a day of real payloads from HA
  recorder history (`ha-prod`) as test fixtures.
- **Done when:** native tests pass on the recorded fixtures, including the 4.91 → 0.00
  L/min case from FR-FL3 and negative idle deltas.

### Firmware: hardware layer

#### [ ] FW-07 Modbus master and Waveshare driver

- **Depends on:** FW-01
- **Covers:** FR-P1, §6.2 commissioning configuration, §6.3, FR-DX2
- **Work:** Choose eModbus or ModbusMaster and record the license in PRD §16. FC04 polling
  of `3x0000–0007` at the configured rate, change-based freshness per channel, and timeout
  handling. A commissioning routine that writes range codes, baud, and address, and reads
  the firmware version. Raw register output over serial and a gated MQTT topic.
- **Done when:** the frame building and freshness logic pass native tests, and the driver
  reads a live module on the bench (verified in BN-04).

#### [ ] FW-08 Board additions: AC relay, relays-off-first, inputs, watchdog

- **Depends on:** FW-01
- **Covers:** FR-A4, FR-A7, FR-DI3, FR-UV1, §7.2 I²C ownership
- **Work:** A driver for the AC module's PI4IOE5V6408 at 0x44 (`REL_EN` on P2). The first
  statement of `setup()` writes every relay off on both expanders and logs the result. DI
  debounce. Hardware watchdog enabled. The `io` task is the only owner of the internal I²C
  bus.
- **Done when:** builds, and on the bench the relays-off write is the first I²C traffic
  after reset (verified in BN-02).

#### [ ] FW-09 Task integration and simulation mode

- **Depends on:** FW-02 to FW-08
- **Covers:** §7.2, FR-A1, FR-DX1, FR-WP2 (legacy switch on DI 4)
- **Work:** `main.cpp` and the five tasks with their queues. Wire the pure modules to the
  board. Phase 1 pump on/off comes from DI 4. A simulation mode injects pressure, pump,
  Droplet, and DI signals so the interlock can be exercised on a bare board.
- **Done when:** on a bare StamPLC in simulation mode, a scripted UV fault latches, holds
  across a reboot, and clears only from the button.

#### [ ] FW-10 MQTT, Discovery, and commands

- **Depends on:** FW-09, IF-01
- **Covers:** §8, FR-A2, FR-A3, FR-A5, FR-HA1, FR-HA2, FR-D2 (expiry), FR-M1 to FR-M4
- **Work:** `comms/mqtt.cpp`, `discovery.cpp`, `commands.cpp`. LWT and availability,
  publish throttling per FR-P8, Discovery under one device, command validation that never
  partially applies, home/away with the stale-means-home fallback, hydrant toggle expiry,
  and calibration commands. Droplet subscription goes through FW-06. The network never
  blocks `logic`.
- **Done when:** native tests cover command validation and Discovery JSON, and on the bench
  the device appears in HA with every IF-01 entity. Safety latches show as read-only.

#### [ ] FW-11 Local UI

- **Depends on:** FW-09
- **Covers:** FR-UI1 to FR-UI4, FR-UV6 (clear path)
- **Work:** Four display pages, forced alert page on fault, buzzer config, a
  confirm-guarded fault clear, and confirm-guarded panel shutdown and enable that work with
  the network down.
- **Done when:** every page renders on the device, and the clear and shutdown actions work
  with Wi-Fi off.

#### [ ] FW-12 Storage, logging, and time

- **Depends on:** FW-09
- **Covers:** FR-A2, FR-DX2, FR-DX5, §7.4, D12
- **Work:** SD event log (FAT32), event buffering during MQTT loss with a summary on
  reconnect, RTC with NTP, and the `store` task.
- **Done when:** a 30-minute broker outage on the bench produces a reconnect summary and no
  gap in the SD log.

### Bench (needs hardware)

Record each result in `docs/bench/<task-id>.md`: setup, method, raw numbers, verdict.

#### [ ] BN-01 Bring-up

- **Depends on:** BN-00 (parts), FW-01
- **Covers:** §4.4, RISK-9, Q5
- **Work:** Assemble the StamPLC and AC module. Flash the scaffold. Exercise the display,
  buttons, relays, DIs, INA226, LM75, RTC, SD, and the AC relay. Check whether GPIO.EXT is
  usable with the AC module on the bus header.
- **Done when:** every peripheral responds, and the GPIO.EXT answer is recorded.

#### [ ] BN-02 Relay state through reset

- **Depends on:** BN-01, FW-08
- **Covers:** RISK-8, Q6, FR-A7
- **Work:** With Relay 1 and the AC relay energized, force a watchdog reset and a panic.
  Check whether each expander holds its outputs, and confirm the relays-off write opens
  them before anything else runs.
- **Done when:** both expanders are characterized, and the relays are off within the
  measured time after reset. **A failure here triggers the D2 fallback review.**

#### [ ] BN-03 Input dropout

- **Depends on:** BN-01
- **Covers:** FR-DI1, FR-DI2, RISK-7, FR-C4 (dropout record)
- **Work:** Drive DI 1 to DI 5 from an adjustable supply with sourcing wiring and record
  each dropout voltage. Test the chosen mains-sense adapter on DI 3.
- **Done when:** every input passes the 2× rule, or the buffering decision is made for all
  inputs together. **A failure here triggers the D2 fallback review.**

#### [ ] BN-04 Waveshare steps 1–4

- **Depends on:** BN-01, FW-07
- **Covers:** §6.2 bench steps 1–4, RISK-1, Q1
- **Work:** Run the commissioning configuration. Measure refresh behavior per channel,
  10-minute noise floor, five-point linearity against a reference meter, and transducer
  loading.
- **Done when:** the poll rate for FR-P1 is fixed from measured data, and the calibration
  table depth for FR-C3 is decided.

#### [ ] BN-05 CT loading on AI4

- **Depends on:** BN-04, CCT40-203 on hand
- **Covers:** §6.2 step 5, RISK-10, Q3
- **Work:** Pass a known current through the CT (a heater or a known resistive load). Read
  the output open-circuit, then landed on AI4.
- **Done when:** the difference is recorded, and the op-amp buffer is either ruled out or
  added to the BOM.

#### [ ] BN-06 Transducer rail noise

- **Depends on:** BN-04, both MIPANs on hand
- **Covers:** §6.2 step 6, RISK-11, D22
- **Work:** Run P1 and P2 on the unfiltered Grove 5 V and record AI3 spread and ratio
  noise. Add the RC filter, then the linear regulator, only if the noise approaches the
  0.5 psi deadband.
- **Done when:** D22 is confirmed or revised.

#### [ ] BN-07 Valve inrush and branch fuse

- **Depends on:** BN-01, the valve or a spare MSV00039
- **Covers:** Q4, RISK-12, RISK-13, FR-V8
- **Work:** Measure valve inrush and travel current on the shared 12 V and watch VIN on the
  INA226. Short the valve branch and confirm the fuse opens without resetting the
  controller, and that DI 5 drops.
- **Done when:** the 750 mA fuse value is confirmed or changed, and no brownout is seen.

#### [ ] BN-08 Phase 1 bench soak and fault injection

- **Depends on:** FW-09 to FW-12, BN-02, BN-03, BN-07
- **Covers:** Phase 1 acceptance, FR-A1, FR-A4
- **Work:** Wire a bench harness: StamPLC, AC module, Waveshare, both MIPANs, the valve or a
  12 V lamp standing in for it, and a toggle switch standing in for the Viqua contact. Run
  at least 72 hours. Inject faults: open the NC wire, blow the branch fuse, hold the Viqua
  "not ready" past warm-up, kill Wi-Fi, stop the broker, force a watchdog reset with the
  valve open, and disconnect RS485.
- **Done when:** every injected fault produces the PRD's response, and the soak log shows
  no unexpected resets. This is the gate for cutover.

### Home Assistant

#### [ ] HA-01 Package skeleton, home/away, hydrant

- **Depends on:** IF-01
- **Covers:** FR-HA1, FR-D2, §8.3
- **Work:** Create `packages/mc_aqualink_package.yaml`. Publish home/away from HA's
  existing presence source to `cmd/away` (retained), and add the hydrant toggle button with
  the phone-app exposure. Check first which presence entity HA already uses.
- **Done when:** the package loads cleanly, and `cmd/away` and `cmd/hydrant` publish as the
  contract says.

#### [ ] HA-02 Phase 1 dashboard and notifications

- **Depends on:** HA-01, FW-10 (or sim publishing)
- **Covers:** FR-D6, FR-M3, RISK-3 mitigation, G7
- **Work:** A dashboard for pressures, valve, UV, pump, and health. Notifications driven by
  the health roll-up, with a prompt, distinct alert for a latched UV fault, since that
  means no water until someone visits the panel. Find the Indigo alerts for this subsystem
  and confirm each has a replacement.
- **Done when:** every Indigo alert being retired has an HA equivalent, checked off in the
  PR description.

### Deployment

#### [ ] DP-01 As-is record and rollback procedure

- **Depends on:** nothing (do before DP-03)
- **Covers:** FR-MG1
- **Work:** Photograph and diagram the current Zen17, Z-Wave switch, Viqua, and valve
  wiring. Write `docs/commissioning/rollback.md`: restoring the original wiring with hand
  tools and no firmware.
- **Done when:** the procedure has been read through at the panel against the real wiring.

#### [ ] DP-02 Panel build

- **Depends on:** BN-03, BN-06, BN-07 (their outcomes change the parts), KiCad schematic
- **Covers:** §6.1, §6.5, §6.6, RISK-13, RISK-14
- **Work:** Build the DIN panel per the schematic: screw terminals for all external
  connections, the branch fuse, the Grove breakout, the RS485 connector, and mains
  segregation. Label every terminal. Check power connections for shorts before first power.
- **Done when:** continuity and insulation checks are recorded, and the panel powers up on
  the bench running the BN-08 firmware.

#### [ ] DP-03 Phase 1 cutover

- **Depends on:** BN-08, DP-01, DP-02, HA-02
- **Covers:** §12 Phase 1 exit
- **Work:** A written step list first, then the cutover: mount the panel, move the Viqua
  feed and contact wiring to the reversed order (FR-UV2), land P1, P2, the valve, and DI 4.
  Verify each Phase 1 function live, including one real UV fault latch and panel clear.
  Disable the Indigo scripts for this subsystem. Remove the Zen17, Z-Wave switch, and
  Mimo2+.
- **Done when:** the Phase 1 exit criteria in §12 are met, and HA shows the system healthy
  for 7 days.

#### [ ] DP-04 Phase 1 calibration

- **Depends on:** DP-03
- **Covers:** FR-C3, FR-P7
- **Work:** Two-point (or multi-point, per BN-04) calibration of P1 and P2 against the
  reference gauge, installed. Record the first auto-zero offsets.
- **Done when:** calibration constants are in NVS and recorded in
  `docs/commissioning/`.

---

## 5. Phase 2 — New sensing, observation only

#### [ ] FW-13 Pump analytics

- **Depends on:** FW-09, FW-04
- **Covers:** FR-WP1 to FR-WP11
- **Work:** `sensors/pump.cpp` and the pump rules in `diagnostics.cpp`. On/off from AI4
  with hysteresis, per-cycle records, rolling stats, start-transient capture with learned
  baseline, short-cycle, dry-run, overload, and CT plausibility. All alerts run log-only.
  Keep the DI 4 cross-check alongside.
- **Done when:** native tests run synthetic current traces through each rule, including a
  dead CT during a pressure rise.

#### [ ] FW-14 Power and UPS

- **Depends on:** FW-09, FW-03
- **Covers:** FR-PW1 to FR-PW7
- **Work:** `sensors/power.cpp`. Mains sense on DI 3, generator-failure alert, UPS shed,
  restore recovery blocked by any safety latch, ride-through timing, enclosure temperature,
  and VIN.
- **Done when:** native tests cover a normal transfer, a generator failure, a shed, and
  recovery with and without a latch.

#### [ ] FW-15 Leak and anomaly detection

- **Depends on:** FW-05, FW-06, FW-13
- **Covers:** FR-D1 to FR-D5
- **Work:** Unmetered-draw state with hydrant suppression and escalation, passive decay
  while home, and the away decay test with its baseline. Unknown, not true, while Droplet
  is stale.
- **Done when:** native tests cover hydrant use, a stale Droplet, a quiet-window draw, and
  decay above baseline.

#### [ ] FW-16 Guided away sequences, high-rate capture, commissioning support

- **Depends on:** FW-11, FW-12, FW-15
- **Covers:** FR-HA3, FR-HA4, FR-DX3, FR-C4
- **Work:** Guided away shutdown and return on the panel and over MQTT, each step
  confirmed. Bounded high-rate SD capture on command. Firmware hooks for the commissioning
  sequence: record running-current profile, drawdown baseline, and decay baseline.
- **Done when:** a full away-and-return runs on the bench with sim inputs and presents the
  decay result.

#### [ ] HA-03 Service counters

- **Depends on:** HA-01
- **Covers:** FR-HA5, FR-UV5 (HA side)
- **Work:** Gallons since filter change and since lamp change, reset by the service
  actions. Days since replacement for both.
- **Done when:** a service action resets the right counters and publishes to `cmd/service`.

#### [ ] HA-04 Flow-based leak detection (log-only)

- **Depends on:** HA-01
- **Covers:** FR-HA10
- **Work:** Continuous-flow detection and the quiet-window micro-leak detector, keeping
  Droplet's own leak alerts. Run them log-only. Use the 2026-11-10 to 11-11 toilet-flapper
  pattern as the first test case from recorder history.
- **Done when:** the detector classifies that historical night correctly.

#### [ ] HA-05 Filter data logging and analytics platform

- **Depends on:** HA-01, FW-10 publishing interval ΔP
- **Covers:** FR-HA6 (collection), D12, D13
- **Work:** Close D13: install pyscript, or pick another fit runner. Log (derived flow,
  interval ΔP) pairs during qualifying samples somewhere that outlives the 31-day recorder.
- **Done when:** pairs are accumulating, and D12 and D13 are marked closed in the PRD.

#### [ ] HA-06 Drawdown, system curve, power trending

- **Depends on:** HA-01, FW-13, FW-14
- **Covers:** FR-HA9, FR-HA11, FR-PW3, FR-PW6 (trend display)
- **Work:** Tank drawdown per cycle, valid only without unmetered draw. Draw versus pressure
  sag. Ride-through trend. Correlate mains loss with other modules to tell a utility outage
  from a generator failure.
- **Done when:** each appears on the dashboard with live data.

#### [ ] DP-05 Phase 2 install

- **Depends on:** FW-13 to FW-16, BN-05
- **Covers:** §12 Phase 2
- **Work:** Install the CCT40-203 on one hot leg of the pump feed (240 V work: breaker off,
  and an electrician if preferred). Install the mains-sense adapter. Flash Phase 2 firmware.
- **Done when:** pump cycles, mains state, and unmetered draw appear in HA.

#### [ ] DP-06 Commissioning sequence

- **Depends on:** DP-05, HA-05
- **Covers:** FR-C4, FR-C6, FR-FL4, FR-HA7, Q7, Q8
- **Work:** Droplet container test at low and high flow. Set the deadband from a night of
  idle data. Step flow rates with clean cartridges to measure `n` and the starting `K`.
  Record the pump running current and start profile, the tank drawdown baseline (compare
  with Amtrol's figure), and the away decay baseline. Cross-check the CT against DI 4, then
  free DI 4.
- **Done when:** every FR-C4 item is recorded in `docs/commissioning/`, and DOC-01 has
  folded the answers into the PRD.

---

## 6. Phase 3 — Analytics enabled

#### [ ] HA-07 Filter fit and service life

- **Depends on:** HA-05, DP-06 (`n`)
- **Covers:** FR-HA6 to FR-HA8
- **Work:** The scheduled fit for `K`, normalized ΔP at 3 gpm, and both service-life
  limits. It can run log-only from Phase 2 onward.
- **Done when:** normalized ΔP trends on the dashboard across at least one cartridge change.

#### [ ] DP-07 Threshold tuning review

- **Depends on:** about 6 months of Phase 2 data (Phase 2 exit)
- **Covers:** RISK-6, FR-WP4
- **Work:** Review the logged analytics against what actually happened. Set the alert
  thresholds for filter, drawdown, leak, and control-box degradation from the data.
- **Done when:** the thresholds are written into the PRD and the NVS defaults.

#### [ ] FW-17 Enable alerting

- **Depends on:** DP-07
- **Covers:** §12 Phase 3
- **Work:** Turn off log-only on the tuned alerts, firmware and HA (HA-04, HA-06, HA-07).
  Add the control-box degradation trend alert (FR-WP4).
- **Done when:** each alert has fired once in a controlled test, or has a recorded reason
  why it can't be.

### Optional Phase 3 tasks

Each becomes its own task when chosen: OTA (D11); the fast pump-current path (§6.4,
needs a positive BN-01 GPIO.EXT result); an energy meter on RS485 (Option B); UPS telemetry
through NUT; WellLink correlation in HA; leak sensors on DI 6–8.

---

## 7. PRD maintenance

#### [ ] DOC-01 Fold bench and commissioning results into the PRD

- **Depends on:** run after BN-07 and again after DP-06
- **Covers:** §17 open questions, §14, §15, §16
- **Work:** Answer the open questions from the bench records, close or revise decisions,
  retire risks that testing closed, and complete the license table.
- **Done when:** PRD v0.6 has no open question the bench could answer.

---

## 8. Task index

| Phase | Task | Title | Needs hardware |
|---|---|---|---|
| 0 | BN-00 | Order hardware | — |
| 0 | IF-01 | MQTT and interface contract | No |
| 0 | FW-01 | Repo scaffold | No |
| 1 | FW-02 | Config and NVS | No |
| 1 | FW-03 | UV and valve interlock | No |
| 1 | FW-04 | Alerts and roll-up | No |
| 1 | FW-05 | Pressure pipeline | No |
| 1 | FW-06 | Droplet ingest | No |
| 1 | FW-07 | Modbus and Waveshare | To verify |
| 1 | FW-08 | Board additions | To verify |
| 1 | FW-09 | Task integration, sim mode | Yes |
| 1 | FW-10 | MQTT and Discovery | To verify |
| 1 | FW-11 | Local UI | Yes |
| 1 | FW-12 | Storage, logging, time | Yes |
| 1 | BN-01 | Bring-up | Yes |
| 1 | BN-02 | Relay state through reset | Yes |
| 1 | BN-03 | Input dropout | Yes |
| 1 | BN-04 | Waveshare steps 1–4 | Yes |
| 1 | BN-05 | CT loading | Yes |
| 1 | BN-06 | Rail noise | Yes |
| 1 | BN-07 | Valve inrush, branch fuse | Yes |
| 1 | BN-08 | Bench soak, fault injection | Yes |
| 1 | HA-01 | Package, home/away, hydrant | No |
| 1 | HA-02 | Dashboard, notifications | No |
| 1 | DP-01 | Rollback procedure | Site |
| 1 | DP-02 | Panel build | Yes |
| 1 | DP-03 | Phase 1 cutover | Site |
| 1 | DP-04 | Pressure calibration | Site |
| 2 | FW-13 | Pump analytics | No |
| 2 | FW-14 | Power and UPS | No |
| 2 | FW-15 | Leak and anomaly | No |
| 2 | FW-16 | Away sequences, capture | To verify |
| 2 | HA-03 | Service counters | No |
| 2 | HA-04 | Flow leak detection | No |
| 2 | HA-05 | Filter logging, D13 | No |
| 2 | HA-06 | Drawdown and trending | No |
| 2 | DP-05 | Phase 2 install | Site |
| 2 | DP-06 | Commissioning sequence | Site |
| 3 | HA-07 | Filter fit, service life | No |
| 3 | DP-07 | Threshold tuning | — |
| 3 | FW-17 | Enable alerting | — |
| — | DOC-01 | PRD v0.6 | — |

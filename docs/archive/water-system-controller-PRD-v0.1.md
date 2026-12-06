# Water System Controller — Product Requirements Document

**Working name:** AquaLink (placeholder — see D1)
**Version:** 0.1 (initial draft)
**Date:** 2026-08-02
**Status:** Draft for review — open decisions tracked in §13

<!-- Original 0.1 draft compiled by Claude from my notes.
This version contain my notes embedded via HTML comments -->

---

## 1. Overview

### 1.1 Summary

AquaLink is a single ESP32-based controller that consolidates monitoring and control of the
household well water system: well pump activity, cartridge filtration, UV disinfection, and the
downstream shutoff valve. It replaces a collection of Z-Wave modules and Indigo-hosted scripts
with one purpose-built device that runs its own safety and control logic locally and publishes
state to Home Assistant over MQTT.

### 1.2 Problem statement

The current system works but is fragmented and dependent on the automation server:

- Control logic lives in Indigo scripts and triggers; the water system stops being managed if the
  automation server is down or being maintained.
- Pressure is sampled every 30 s by a Mimo2+ — far too coarse to resolve a pump cycle, a
  drawdown event, or the pressure differential across the filters *during actual flow*.
- Pump monitoring is binary (current switch on/off) with no load information.
- There is no flow measurement, so there is no way to normalize filter differential pressure
  against flow rate, to compute gallons through a filter, or to detect leaks.
- Filter age/capacity is tracked manually, if at all.
- UPS state is not visible to the water system logic.

### 1.3 Goals

| # | Goal |
|---|------|
| G1 | Consolidate all water-system I/O onto one ESP32-based controller |
| G2 | Run all safety-critical logic locally; degrade gracefully without HA/MQTT/Wi-Fi |
| G3 | Sample pressure fast enough to characterize pump cycles and flow-dependent filter ΔP |
| G4 | Derive a defensible filter-fouling / remaining-capacity metric, not just an hour meter |
| G5 | Measure real pump load and detect pump/tank faults (short cycling, dry run, waterlogged tank) |
| G6 | Add whole-house flow measurement and volume totalization |
| G7 | Expose everything to Home Assistant via MQTT with Discovery; retire the Indigo dependency |
| G8 | Preserve or improve the existing fail-safe behavior of the UV interlock |

### 1.4 Non-goals (v1)

- Replacing the mechanical pressure switch or directly controlling the well pump.
- Water quality sensing (TDS, chlorine, hardness, turbidity).
- Softener / conditioner control.
- Whole-home leak *shutoff* beyond the existing post-UV valve (that valve is the only actuator).
- Battery-backed operation beyond what the existing UPS provides.

---

## 2. Existing system (as-is)

### 2.1 Water path

```
Well pump ──► pressure tank ──► [P1] ──► Viqua D4+ filters ──► [P2] ──► Viqua UV ──► gate valve ──► house
                    ▲
            mechanical pressure switch (controls pump)
```

### 2.2 Components

| Component | Detail |
|---|---|
| Well | Standard pressure tank + mechanical pressure switch (pump control) |
| Filtration / UV | Viqua D4+ filter and UV purification system |
| P1 | Honeywell MIPAN2XX100PSAAX, pre-filter |
| P2 | Honeywell MIPAN2XX100PSAAX, post-filter / pre-UV |
| Transducer power | Dedicated 5 V supply |
| Shutoff valve | U.S. Solid MSV00039 motorized valve, post-UV; 12 V applied = open, removed = closed |
| Viqua power | Z-Wave switch |
| Valve power | Zooz Zen17 relay **in series with** the Viqua dry contact + 12 V DC supply |
| Viqua dry contact | Open when lamp not ready or lamp output low |
| Zen17 GPIN 1 | 12 V present at valve (relay on + no 12 V ⇒ UV controller error) |
| Zen17 GPIN 2 | Current switch on well pump power (on/off only) |
| ADC host | Mimo2+ sampling P1/P2 at 30 s via optimized Python script |
| Automation | Indigo — controls, scripts, triggers |
| UPS | Liebert PST5, 350 VA; intended to bridge outages < ~1 min only |

<!-- Add filter types to 2.2 list. This info should also be useful in computing filter life. These filters typically do not have a total flow lifespan is life is highly dependent on sediment load.
Filter1 - Sediment Pentek DGD-2501-20
Filter2 - Carbon Pentek EPM-20BB 

Add mechanical pressure switch type - Square D Pumptrol 9013FSG2M4. Low pressure cutoff of 10psi. -->

### 2.3 Behavior to preserve

**R-LEGACY-1.** The UV interlock must remain a *hardware* series interlock. The Viqua dry contact
stays wired in series with the controller's valve relay, so the valve cannot be held open by
firmware alone when the UV lamp is not ready. Firmware is permitted to close the valve, never to
override the lamp interlock.

**R-LEGACY-2.** Loss of power to the controller must result in a closed valve (inherent: valve
closes when 12 V is removed). No change.

**R-LEGACY-3.** The "relay commanded on but no 12 V sensed at the valve" condition must continue
to be detected and reported as a UV controller fault.
<!-- This condition sense may become moot if alternate method of Viqua dry contact sense is used. -->

---

## 3. Scope

### 3.1 In scope (v1)

- Viqua AC power control
- Valve 12 V control and valve-power sense
- High-rate dual pressure acquisition, filtering, and derived metrics
- Filter differential-pressure fouling model, service life tracking, replacement logging
- Well pump load monitoring (true current / power, not just on/off)
- Whole-house flow rate and volume totalization
- AC mains-present sense and UPS state consumption
- Local control logic with autonomous fail-safe behavior
- MQTT publication with HA Discovery; local display and buttons
- Migration path off Indigo for this subsystem

### 3.2 Deferred / future

- Leak-sensor inputs (spare DI reserved), freeze detection beyond enclosure temperature
- Pump soft-start / VFD integration
- Second-stage or point-of-use filter monitoring
- Water heater / recirculation integration

---

## 4. Architecture

### 4.1 Topology

```
                       ┌──────────────────────────────┐
  P1, P2 (0.5–4.5V) ───┤ ADS1115 (I²C, Grove A)       │
  5V rail sense     ───┤                              │
                       │                              │
  Flow meter pulses ───┤ GPIO.EXT (PCNT hw counter)   │
                       │                              │
  Pump energy meter ───┤ RS485 / Modbus RTU  ──────►  │   ESP32-S3 (StamPLC)
                       │                              │        │
  12V-at-valve      ───┤ Opto DI                      │        │ Wi-Fi
  Mains present     ───┤ Opto DI                      │        ▼
  (spare DI x4-5)   ───┤                              │   Mosquitto MQTT
                       │                              │        │
  Viqua AC          ◄──┤ Relay 1                      │        ▼
  Valve 12V         ◄──┤ Relay 2 (series w/ Viqua DC) │   Home Assistant
  (spare relays x2) ◄──┤                              │   (HA MQTT Discovery)
                       └──────────────────────────────┘
```

UPS battery/runtime detail is read by Home Assistant from the Liebert PST5 over USB (NUT) and is
**not** required for the controller's local safety logic — the controller derives "on battery"
locally from its own mains-present input (§5.7).

<!-- No, UPS battery status is not required for controller operation. However, we may need to provide a way to relay USB data from UPS to HA. -->

### 4.2 Control authority model

Three-layer model, in priority order:

1. **Hardware interlock** — Viqua dry contact in series with valve power. Not overridable.
2. **Local firmware logic** — all protective actions (close valve on fault, alarm conditions,
   safe defaults). Runs regardless of network state.
3. **Home Assistant** — presentation, history, long-horizon automations, user overrides, and
   notifications. Advisory only; loss of HA must not change the physical state of the system.

### 4.3 Platform

Baseline: **M5Stack StamPLC** (Stamp-S3A / ESP32-S3, 8 opto-isolated DI at 5–36 V, 4 relays rated
5 A @ 250 VAC / 28 VDC, PWR-485 and PWR-CAN, 2× Grove/HY2.0, GPIO.EXT, 1.14" 135×240 display,
3 buttons, buzzer, microSD, RTC, onboard LM75 temperature and INA226 supply monitoring, 6–36 V DC
input, DIN rail).

Two constraints this imposes, both important:

- **No native analog inputs.** The DI channels are opto-isolated digital only. Pressure
  acquisition must go to an external ADC on I²C (§6.2). The optional StamPLC IO expansion module
  offers 0–10 V / 0–20 mA analog inputs, but it is an isolated STM32-fronted module of unspecified
  resolution and sample rate, and our sensors are 0.5–4.5 V ratiometric — a dedicated ADS1115 is
  the better fit for the ΔP precision this project needs.
- **The opto DI channels are read through an I²C expander**, i.e. polled, not interrupt-driven
  hardware inputs. They are fine for slow states (12 V present, mains present) and unsuitable for
  flow-meter pulse counting. The flow input must land on a real ESP32 GPIO via GPIO.EXT so the
  hardware pulse counter (PCNT) can be used.

Alternatives considered and open for discussion in D2: a plain ESP32-S3 dev board plus discrete
DIN relay/opto modules (cheaper, more GPIO, more assembly), or a Kincony / Olimex ESP32 relay
board (more I/O, less polished, weaker software story). StamPLC's advantages are enclosure, DIN
mount, wide-input supply, isolation, and an on-device UI for local diagnostics.

<!-- Agree with StamPLC advantages. Robust controller form factor with terminal blocks highly desirable. -->

### 4.4 Firmware approach

Custom C++ firmware (Arduino/ESP-IDF via PlatformIO) acting as its own MQTT client with HA
Discovery — consistent with the approach chosen for the GateLink project, for the same reasons:
observability, reuse of the existing Mosquitto broker, and codebase symmetry across projects.

ESPHome was considered. It would handle sensors and relays with far less code, but this system
needs stateful, multi-condition safety logic (interlocks, fouling model, cycle analytics,
debounced fault latching) that is awkward to express in YAML and hard to unit test — and StamPLC
support in ESPHome currently requires custom components for the power/expander chips anyway.
See D3.

---

## 5. Functional requirements

### 5.1 Pressure acquisition

**FR-P1.** Acquire P1 (pre-filter) and P2 (post-filter) continuously at a configurable rate,
default **10 Hz** per channel, with a supported range of 1–20 Hz.

**FR-P2.** Because the MIPAN2XX transducers are ratiometric to their 5 V supply, a third ADC
channel shall monitor the 5 V rail through an identical divider. All pressure conversions shall be
computed ratiometrically against the measured rail, not against an assumed 5.000 V.

**FR-P3.** Convert to engineering units using the sensor transfer function
`psi = 100 × (Vout/Vsupply − 0.10) / 0.80` (0.5–4.5 V over 0–100 psi), with per-channel
offset and span calibration constants stored in NVS.

**FR-P4.** Detect and report out-of-range sensor conditions: `Vout/Vsupply < 0.05` (open/short to
ground) or `> 0.95` (short to supply), sustained for > 1 s ⇒ sensor fault, that channel's readings
marked invalid.

**FR-P5.** Maintain rolling statistics per channel over a configurable window (default 10 s):
instantaneous, mean, min, max, and slope (psi/s).

**FR-P6.** Compute **ΔP = P1 − P2** at each sample, plus its rolling mean.

**FR-P7. Zero-flow auto-zero.** When flow is zero and both pressures are stable for a
configurable dwell (default 60 s), the true ΔP across the filter housings is ≈ 0. The controller
shall record the measured ΔP under those conditions as the *differential offset* and subtract it
from subsequent ΔP calculations. Maintain a rolling median of the last N auto-zero samples
(default N=20) rather than trusting any single event. Publish the current offset — a drifting or
large offset is itself a diagnostic (sensor aging).

> Rationale: each transducer is only ±1–2 % FS accurate, i.e. ±1–2 psi, which is the same order as
> the ΔP we're trying to trend. Without offset cancellation the fouling metric is noise.

**FR-P8.** Publish pressure at a reduced rate to avoid flooding MQTT: default 1 Hz while a flow
event is active, otherwise on-change (deadband, default 0.5 psi) with a 60 s heartbeat.

### 5.2 Flow measurement

**FR-F1.** Measure whole-house flow with a pulse-output flow meter on the line downstream of the
valve. Pulses shall be counted with the ESP32 PCNT hardware counter, not by polled GPIO.

**FR-F2.** Configurable K-factor (pulses per gallon or per litre), settable at runtime and stored
in NVS, with a field-calibration mode (§10.3).

**FR-F3.** Report instantaneous flow rate (GPM), with a configurable low-flow cutoff below which
flow is reported as zero (default: fewer than 2 pulses in 5 s).

**FR-F4.** Maintain non-volatile totalizers: lifetime volume, volume since filter change, volume
since UV lamp change, daily volume, and per-flow-event volume. Totalizers shall survive reboot
(NVS write throttled — commit at most once per minute and on clean shutdown).

**FR-F5.** Define a **flow event**: begins when flow exceeds the cutoff, ends after flow has been
below cutoff for a configurable debounce (default 10 s). Per event, record start time, duration,
volume, peak flow, mean flow, mean ΔP, and whether the pump ran.

### 5.3 Filter condition and service life

**FR-FC1.** ΔP shall only be interpreted for fouling purposes while flow is above a minimum
threshold (default 1.5 GPM) and stable. Static ΔP is meaningless.

**FR-FC2.** Fit a flow-normalized resistance model. Cartridge filter ΔP follows approximately
`ΔP = K · Q^n` with n ≈ 1.8–2.0. The controller shall:
- accumulate (Q, ΔP) pairs during qualifying flow,
- maintain a rolling estimate of **K** (least-squares on log Q vs log ΔP, with n either fitted or
  pinned to a configured constant — see D5),
- report **ΔP normalized to a reference flow Qref** (default 5 GPM) as the primary trend metric:
  `dP_norm = K · Qref^n`.

**FR-FC3.** Record `K_clean` at filter replacement (first qualifying measurements after a
"filter replaced" event). Report **fouling index = K / K_clean**.

**FR-FC4.** Estimate remaining capacity from the worst case of three independent limits, each
configurable and each individually reported:
- **Pressure limit:** `dP_norm` vs. a replacement threshold (default 15 psi).
- **Volume limit:** gallons since replacement vs. rated cartridge capacity.
- **Time limit:** days since replacement vs. rated service interval (default 365 days).

Publish a single `filter_remaining_pct` = 100 × (1 − max of the three fractional consumptions),
plus the individual fractions and the limiting factor.

**FR-FC5.** Project a replacement date by extrapolating the `dP_norm` trend and the volume rate;
publish `filter_days_remaining_est` with an explicit confidence/insufficient-data state.

**FR-FC6.** Provide a "filter replaced" action (MQTT command, and a local button/menu action)
that resets the volume and time counters, clears `K_clean`, timestamps the event, and appends a
record to a service log on the microSD card and in an MQTT retained topic.

**FR-FC7.** Alert states: `filter_ok`, `filter_service_soon` (default ≥ 80 % consumed),
`filter_service_now` (≥ 100 %), `filter_restricted` (`dP_norm` above a hard limit, default
25 psi) — the last of which may trigger a protective action per D6.

### 5.4 UV system control

**FR-UV1.** Control AC power to the Viqua via a relay output.

**FR-UV2.** Enforce a configurable **lamp warm-up window** after power-on (default 120 s) during
which the valve shall not be commanded open, independent of the Viqua's own dry-contact behavior.

<!-- Could possibly use secondary viqua dry contact sensing to determine end of warm up period -->

**FR-UV3.** Enforce a **minimum on-time** and **minimum off-time** for UV power (defaults 15 min
and 5 min) to prevent lamp-life-shortening cycling from automation churn.

**FR-UV4.** Sense the Viqua dry-contact state independently (not only in series with the valve
relay), so the controller can distinguish "UV not ready" from "valve wiring/supply fault".
See D4 for the wiring approach.

**FR-UV5.** Track UV lamp hours and days since lamp replacement; alert at configurable thresholds
(default: warn at 11 months, alarm at 12 months / manufacturer interval). Provide a "UV lamp
replaced" reset action mirroring FR-FC6.

**FR-UV6.** Latch and report a **UV controller fault** when the valve relay is commanded closed
(energized) but 12 V is not sensed at the valve for longer than a debounce (default 5 s), per
R-LEGACY-3. Latched faults require explicit acknowledgement to clear.

### 5.5 Valve control

**FR-V1.** Control the valve's 12 V supply via a relay, wired in series with the Viqua dry contact
(R-LEGACY-1).

**FR-V2.** Sense 12 V presence at the valve via an opto-isolated DI.

**FR-V3.** Report a valve state model of `open`, `closed`, `opening`, `closing`, `fault`, using
the 12 V sense plus a configurable travel time (default 15 s, per the MSV00039's rated travel).

**FR-V4.** Default state on boot: **closed**, until UV-ready and warm-up are satisfied. The
controller shall not "restore" an open valve on reboot without re-validating the interlock chain.

**FR-V5.** Provide commanded modes: `auto` (interlock-driven), `force_closed` (maintenance /
away / leak response), and `open_request`. There is no "force open" — opening always requires the
interlock to be satisfied.

**FR-V6.** Rate-limit valve cycling (minimum dwell between transitions, default 30 s) to protect
the actuator.

### 5.6 Well pump monitoring

**FR-WP1.** Replace the binary current switch with a measurement device that reports true RMS
current, and preferably real power and accumulated energy. See D7 for device selection — the well
pump is very likely 240 V split-phase, which rules out the common 120 V-oriented single-phase
modules and narrows the choice to (a) a CT with an RMS-to-DC or energy-monitor front end, or (b) a
240 V-capable Modbus RTU meter on RS485.

**FR-WP2.** Derive pump on/off from a current threshold with hysteresis and debounce, replacing
the current switch. Retain a spare DI so the existing current switch can be kept in parallel
during commissioning for cross-validation.

**FR-WP3.** Per pump cycle, record: start time, run duration, mean and peak current, energy
consumed, pressure at start, pressure at end, pressure rise rate, and volume delivered
(from the flow meter, where the cycle is refilling the tank).

**FR-WP4.** Maintain: cycles today, cycles per hour (rolling), total run hours, total starts,
total energy, mean cycle duration, and duty cycle.

**FR-WP5. Short-cycle detection.** Alert when cycles-per-hour during sustained draw exceeds a
threshold (default 10/hr) or when mean cycle duration drops below a threshold (default 30 s) —
the classic signature of a waterlogged pressure tank or failed bladder.

**FR-WP6. Tank health trend.** Track drawdown volume per cycle (gallons delivered between pump
cutout and next cutin) and trend it. A steady decline indicates loss of air precharge. Publish
`tank_drawdown_gal` and a `tank_health_pct` relative to a baseline captured at commissioning.

**FR-WP7. Dry-run / loss-of-prime detection.** Alert when the pump is running with current
significantly below its normal running band (default: < 60 % of learned mean) or when the pump has
run longer than a maximum expected run time (default 15 min) without P1 reaching normal cutout
pressure.

**FR-WP8. Locked-rotor / overload indication.** Alert on current above a configurable multiple of
the learned running current (default 1.4×) sustained beyond start-surge duration (default 2 s).

**FR-WP9.** Learn nominal running current automatically over the first N healthy cycles and after
any manual reset, storing it in NVS.

> Note: the controller does not switch the pump. All pump conditions are **alarm and notify only**
> in v1. Any future pump lockout capability is out of scope and would require a separate contactor
> and careful safety review.

### 5.7 Power and environment monitoring

**FR-PW1.** Sense **AC mains present** locally via an opto DI driven from a small DC supply on a
*non-UPS* utility circuit. This gives the controller an autonomous "we are on UPS battery" signal
that does not depend on the network.

**FR-PW2.** On mains loss, enter **power-save/ride-through** behavior: suppress non-essential
actuation (no UV power cycling, no discretionary valve movement), continue monitoring, and
publish the event immediately.

**FR-PW3.** Because the PST5 is a 350 VA unit intended to bridge < 1 min outages, define a
**graceful shed** at a configurable outage duration (default 45 s): command the valve closed and
cut UV power so that the system reaches a known safe state before the UPS is exhausted, and record
the reason for the shutdown so recovery is clean.

**FR-PW4.** On mains restore, run a defined recovery sequence: verify sensors, power UV, wait for
warm-up (FR-UV2), then return the valve to `auto`.

**FR-PW5.** Detailed UPS telemetry (battery charge, estimated runtime, load, self-test status,
battery-replacement warning) shall be read by Home Assistant from the PST5 via USB using Network
UPS Tools on the HA host, and surfaced as HA entities. The controller may optionally subscribe to
an HA-published MQTT topic for UPS state, but shall never depend on it for a protective action.
See D8.

**FR-PW6.** Publish enclosure temperature (onboard LM75) and controller supply voltage/current
(onboard INA226). Alert on enclosure temperature below a freeze-risk threshold (default 40 °F) —
this equipment room is worth knowing about.

### 5.8 Derived intelligence / alerting

**FR-D1. Continuous-flow leak detection.** Alert when flow remains above a threshold continuously
for longer than a configurable duration (default: > 0.5 GPM for 30 min).

**FR-D2. Micro-leak detection.** Alert when pump cycles occur during a configured quiet window
(e.g. 01:00–05:00) with no corresponding flow event, or when small flow events recur at regular
intervals with no household activity.

<!-- Add external leak detection (outside of the home) based on pressure. If pressure falls during quiet window of no flow, could indicate either a outdoor pipe leak or pump backflow/foot valve leak. -->

**FR-D3. Away mode.** Accept an `away` command from HA. In away mode, tighten leak thresholds
(default: any flow event > 5 gallons or > 5 minutes triggers an alert) and optionally auto-close
the valve after a configurable delay (D6).
<!-- System is shut down, valve closed, uv off, well pump breaker off for away periods of greater than 24 hours. Little trust in automated response during away periods due to past experiences. This is a good time to monitor for pressure drop between well and valve. -->

**FR-D4. System health summary.** Publish a single roll-up state (`ok`, `attention`, `fault`) with
a human-readable reason string, so HA can drive one badge/notification rather than twenty.

**FR-D5.** All alerts shall be latched with timestamps, individually acknowledgeable, and
rate-limited to prevent notification storms.

<!-- Low pressure restart warning. If line pressure drops below 10psi, pressure switch will cut off and require manual restart to restore pump operation. -->

---

## 6. Hardware design

### 6.1 I/O allocation (StamPLC baseline)

| Channel | Assignment | Notes |
|---|---|---|
| Relay 1 | Viqua AC power | 120 VAC; see D9 re: retaining vs. replacing the Z-Wave switch |
| Relay 2 | Valve 12 V | In series with Viqua dry contact |
| Relay 3 | Spare | Reserved (e.g. alarm/annunciator) |
| Relay 4 | Spare | Reserved |
| DI 1 | 12 V present at valve | 12 V within the 5–36 V DI range |
| DI 2 | Viqua dry-contact state | Independent sense, see D4 |
| DI 3 | AC mains present (non-UPS circuit) | Via small 12 V DC supply |
| DI 4 | Existing pump current switch | Retained for commissioning cross-check |
| DI 5–8 | Spare | Reserved for leak sensors, float switch, second valve |
| Grove A (I²C) | ADS1115 — P1, P2, 5 V rail sense | Ch 3 spare |
| GPIO.EXT | Flow meter pulse input | Hardware PCNT; must not use a polled opto DI |
| PWR-485 | Pump energy meter (Modbus RTU) | Per D7 |

### 6.2 Pressure front end

- **ADS1115** 16-bit ΔΣ ADC, powered at 3.3 V, I²C on Grove A.
- Each sensor output through a 2:1 divider (e.g. 10 kΩ/10 kΩ, 1 % or better, matched sets), giving
  0.25–2.25 V at the ADC; PGA set to ±4.096 V FSR ⇒ 125 µV/LSB ⇒ ~0.006 psi/LSB at the sensor.
  ADC resolution is deliberately far better than sensor accuracy so that averaging and offset
  cancellation are limited only by the sensors.
- A third divider of identical ratio on the 5 V rail for ratiometric correction (FR-P2).
- Sensor supply remains the existing dedicated 5 V supply. Add local bypass capacitance at the ADC
  and RC low-pass (≈ 100 Hz corner) on each sensor input to reject pump-start electrical noise and
  water hammer transients.
- Ground: sensor supply ground, ADC ground, and controller ground must be common; document the
  single-point ground in the build notes.

  <!-- Can M5 PLC IO module be used? Whatever module used here needs to have screw terminal blocks for termination of sensor probe lines. -->

### 6.3 Flow meter

Requirements: 1" NPT (confirm line size — D10), NSF-61 / potable-rated wetted materials, pulse
(Hall effect) output, rated ≥ 20 GPM, operating pressure ≥ 100 psi. Turbine/paddle-wheel types
with brass or lead-free-brass bodies are the practical choice. Install downstream of the valve
with the manufacturer's required straight-pipe run upstream (typically 10× diameter) — this
matters more than the meter's spec sheet accuracy for real-world results.

Pulse conditioning: pull-up to 3.3 V, series resistor, and clamping into GPIO.EXT. Confirm the
selected meter's output type (open-collector vs. push-pull, and its supply voltage) before
finalizing.

<!-- 3/4" pex is the pipe run where a flow sensor will be installed. Flow sensor chosen needs to not reduce existing flow rate - max flow is likely determined by filters, but don't need to add more flow restriction in flow sensor.

Rather than mechanical flow detection, could non-intrusive ultrasonic be used? There would be some loss of resolution, but minor.

Compare "build your own" flow measurement approach with using off the shelf products such as droplet. -->

### 6.4 Pump current sensing

See D7. Both candidate paths:

- **(a) Split-core CT** (e.g. 30–50 A) into a burden + RMS front end feeding the spare ADS1115
  channel. Simple, isolated, current-only, no energy or power factor.
- **(b) Modbus RTU energy meter** with external CT on the RS485 bus. Gives true RMS current,
  voltage, real power, power factor and kWh — much richer diagnostics for FR-WP7/FR-WP8 — but
  requires a 240 V-capable unit and mains-side wiring in the pump circuit.

Preference is (b) for the diagnostic value, contingent on confirming pump voltage/phase and
selecting a UL/ETL-listed device suitable for the installation.

<!-- 240v split phase. Pump motor 1hp or less. -->

### 6.5 Enclosure and installation

- DIN rail in an enclosure adjacent to the existing Viqua/valve wiring.
- Mains-carrying conductors physically segregated from sensor wiring; sensor runs shielded where
  they parallel power.
- The controller shall be powered from the existing UPS (it must survive the outage it is
  reporting on); the mains-present sense supply must **not** be on the UPS.
- Controller supply: 12 V from the existing 12 V DC supply if it has headroom (StamPLC accepts
  6–36 V), otherwise a dedicated supply. Confirm the 12 V supply's rating against valve inrush.

  <!-- Require screw terminal blocks for all external connections to controller module. -->

---

## 7. Software design

### 7.1 Structure

```
src/
  main.cpp              — setup, task creation
  config/               — compile-time defaults, NVS-backed runtime config
  hal/                  — StamPLC board abstraction (relays, DI, display, buttons, RTC, INA226)
  sensors/
    pressure.cpp        — ADS1115 acquisition, scaling, ratiometric correction, filtering
    flow.cpp            — PCNT, K-factor, totalizers, flow events
    pump.cpp            — energy meter / CT, cycle detection and analytics
    power.cpp           — mains sense, UPS-related state
  logic/
    interlock.cpp       — UV/valve interlock state machine
    filter_model.cpp    — ΔP normalization, K estimation, capacity model
    diagnostics.cpp     — pump/tank/leak rules, alert latching
    scheduler.cpp       — timers, dwell/min-on-off enforcement
  comms/
    mqtt.cpp            — connection, LWT, publish throttling
    discovery.cpp       — HA MQTT Discovery payloads
    commands.cpp        — inbound command handling and validation
  ui/
    display.cpp         — local status pages
    buttons.cpp         — local actions and menu
  storage/
    nvs_store.cpp       — config, calibration, totalizers
    sdlog.cpp           — event/service log, CSV ring buffer
```

### 7.2 Tasking

FreeRTOS tasks, pinned appropriately:

| Task | Rate | Responsibility |
|---|---|---|
| `sample` | 10 Hz+ | ADC reads, PCNT snapshot, DI poll; timing-critical; no network |
| `logic` | 2 Hz | State machines, interlocks, diagnostics, alert evaluation |
| `comms` | event/1 Hz | MQTT publish/subscribe, Wi-Fi supervision |
| `ui` | 10 Hz | Display and buttons |
| `store` | 1/min | Throttled NVS commits, SD logging |

**Hard rule:** the `logic` task must never block on network I/O. Comms failures are observed via
state flags, never by blocking.

### 7.3 Local autonomy requirements

**FR-A1.** All of §5's protective behavior shall execute with Wi-Fi and MQTT down.

**FR-A2.** On MQTT loss, continue local operation, buffer the event log to SD, and publish a
backfill summary on reconnect (not a full replay of high-rate data).

**FR-A3.** MQTT Last Will and Testament shall mark the device offline; HA availability topics
shall be used for every entity.

**FR-A4.** Watchdog: hardware WDT enabled; a firmware fault shall result in reboot to the safe
default state (valve closed, per FR-V4).

**FR-A5.** Commands from MQTT shall be validated and range-checked; a malformed or out-of-range
command is rejected and logged, never partially applied.

### 7.4 Time

RTC (RX8130CE) provides timekeeping across reboots; NTP syncs when the network is available.
Service-life and cycle analytics depend on monotonic elapsed time, which shall be tracked
independently of wall-clock so an NTP step does not corrupt totals.

---

## 8. Home Assistant / MQTT integration

### 8.1 Topic structure

Base: `aqualink/<device_id>/`

| Topic | Direction | Content |
|---|---|---|
| `status` | pub (LWT/retained) | `online` / `offline` |
| `state/pressure` | pub | P1, P2, ΔP, ΔP offset, validity flags |
| `state/flow` | pub | GPM, totalizers, current event |
| `state/pump` | pub | on/off, current, power, cycle stats |
| `state/uv` | pub | power state, ready, lamp hours, fault |
| `state/valve` | pub | state, mode, 12 V sense |
| `state/filter` | pub (retained) | dP_norm, fouling index, remaining %, limiting factor |
| `state/power` | pub | mains present, enclosure temp, supply V/I |
| `state/health` | pub (retained) | roll-up, active alerts, reasons |
| `cmd/uv` | sub | `on`/`off`/`auto` |
| `cmd/valve` | sub | `auto`/`closed`/`open_request` |
| `cmd/away` | sub | `on`/`off` |
| `cmd/service` | sub | `filter_replaced`, `lamp_replaced`, `ack_alerts`, `reset_baseline` |
| `cmd/config` | sub | runtime configuration set (validated) |
| `config/...` | pub (retained) | HA Discovery payloads |

Payloads are JSON. Discovery uses a single device entry so all entities group under one HA device.

**FR-M1.** Entities shall use native HA sensor device classes and units (`pressure`/psi,
`volume_flow_rate`/GPM, `water`/gal with `state_class: total_increasing`, `current`/A,
`power`/W, `energy`/kWh, `temperature`/°F) so statistics, the energy dashboard, and the water
dashboard work without templating — consistent with the "keep the HA interface lightweight, use
native interfaces" preference from GateLink.

**FR-M2.** Binary sensors for pump running, mains present, UV ready, valve open, and each latched
fault. Switches for UV power and away mode. Buttons for the service actions. Numbers for the
user-adjustable thresholds that are worth exposing.

**FR-M3.** High-rate pressure data shall **not** be streamed to HA at full rate. HA receives the
1 Hz / on-change stream (FR-P8). Full-rate data is available on the device for diagnostics and, if
needed, written to SD.

### 8.2 What stays in HA

Long-horizon and cross-system automations: notifications, seasonal/vacation scheduling, dashboard
presentation, statistics and long-term trends, and correlation with other systems. Nothing
protective.

---

## 9. Local UI

**FR-UI1.** Display pages cycled with the three buttons: (1) summary — pressures, flow, pump,
valve, UV; (2) filter condition; (3) pump/tank stats; (4) network/MQTT status and device info;
(5) alerts.

**FR-UI2.** Any active fault shall force the display to the alert page and may sound the buzzer
(configurable, default off — this is in a utility space, not a bedroom).

**FR-UI3.** A confirm-guarded local action menu for: valve force-closed, UV on/off, filter
replaced, lamp replaced, acknowledge alerts. Local actions must work with the network down.

<!-- I like this. Definitely want to be able to shut down or enable water system from panel buttons/ui. -->

---

## 10. Configuration, calibration, commissioning

**FR-C1.** All thresholds, intervals, K-factors, and calibration constants stored in NVS with
sane compile-time defaults; settable over MQTT and viewable on the display.

**FR-C2.** Config schema versioned; a version mismatch triggers a defined migration or a reset to
defaults with a logged warning.

**FR-C3. Flow calibration mode.** Start totalizing from zero, run a measured volume (e.g. fill a
known container), enter the actual volume, and the controller computes and stores the corrected
K-factor.

**FR-C4. Pressure calibration.** Two-point offset/span entry per channel against a reference
gauge; plus the automatic differential auto-zero of FR-P7.
<!-- How linear are the ADS1115 channels? Previous implmentation with Mimo2+ required 6 calibration points to interpolate the non-linearity of the ADC. -->

**FR-C5. Baseline capture.** A commissioning action that captures `K_clean`, nominal pump running
current, and baseline tank drawdown in one guided sequence.

**FR-C6.** Firmware update: USB for v1, consistent with the GateLink decision. OTA is a candidate
for later given this device is indoors and network-connected (D11).

---

## 11. Development and diagnostics

**FR-DX1.** A simulation/bench mode that injects synthetic pressure, flow, and pump signals so
control logic and the filter model can be exercised without water.

**FR-DX2.** Raw-value diagnostic output (ADC counts, computed volts, ratiometric ratio, PCNT
counts) over serial and on an MQTT diagnostic topic, gated behind a debug flag.

**FR-DX3.** High-rate capture: on command, log full-rate pressure/flow to SD for a bounded window
(default 5 min) for offline analysis of pump cycles and water hammer.

**FR-DX4.** Unit tests for the pure-logic modules (filter model, cycle analytics, interlock state
machine) runnable on host via PlatformIO's native environment — these are the parts most worth
testing and the easiest to test without hardware.

**FR-DX5.** Structured, level-controlled logging with a runtime-adjustable verbosity.

---

## 12. Migration and rollout

| Phase | Content |
|---|---|
| 0 | PRD agreed; hardware selected and ordered; repo scaffolded (GitHub + VS Code + Claude Code) |
| 1 | Bench build: StamPLC + ADS1115 + flow meter + simulated loads; core firmware, MQTT, HA entities |
| 2 | Parallel install: pressure, flow, pump sensing live alongside existing Indigo control; **no actuation**. Collect real data; validate the filter model and pump analytics against reality |
| 3 | Take over actuation: valve and UV relays moved to the controller; Zen17 and Z-Wave switch removed or left in place de-energized (D9). Indigo scripts for this subsystem disabled but retained |
| 4 | Retire Mimo2+ sampling and the Indigo water-system logic; HA becomes the sole UI for this subsystem |

**FR-MG1.** Phase 2 must run long enough to see at least one full filter fouling curve segment and
a representative range of household draws — realistically several weeks — before the model's
thresholds are trusted for alerting.

<!-- Filter life in practice has typically been about 6mo. -->

**FR-MG2.** A documented rollback: the original wiring (Zen17 + Z-Wave switch + Viqua dry contact)
can be restored with hand tools and no firmware, and the restoration procedure shall be written
down before Phase 3 begins.

<!-- May want to consider modifying phasing a bit. Filter sediment load sensing via delta P is a longer term goal. Could introduce basic functionality similar to what exists today and cut over earlier. Add in advanced features at later phase after sufficient data has been accumulated to refine algorithms/constants.

Existing functional operation is mainly constrained to things controlled/monitored by zwave switch (uv power)zen17 (valve state, pump on/off). Existing system monitors pressure with mimo2+ and displays only. -->

---

## 13. Open decisions

<!-- Answers to decision notes

D1 - AquaLink is fine for now. There may be a future project at the well, so reserve WellLink for the future.
D2 - Though not married to StamPLC, packaging with breakout terminals is very valuable to me. Using lower cost modules which require build-your-own connections and breakout can end up costing as much or more, and still be kludgy. Also like that it already has isolation and relays built in. Much cleaner. Will to consider other modules with these types of features which may be better suited.
D3 - ok for now. Only other alternative is ESPhome which sounds incomplete anyway.
D4 - Good point - the Viqua dry contact interface has NO COM NC pins. Full definition of relay state can be found in the Viqua D4+ Owners Manual (publication 520351-R_RevD) section 4.6. Currently using NO and COM pins in series failsafe valve circuit. Could use NC for indicator. Do no see any ratings on these relay contact, but am assuming no problem with 12v dc and the 5w load of the valve.
D5 - can you explain
D7 - 240v split phase pump 3/4-1hp. 20A double pole breaker.
D8 - PST5 has a USB Type B connection. HA server not close enough for direct USB connection.
D9 - intend to repurpose Zwave switch and zen17. The goal is that aqualink will replace them.
D10 - 3/4 pex. Straight vertical 13" span after valve and before a 90. I can do the plumbing if an in line flow meter must be installed.
D11 - Could support OTA here, but could also require update via usb. 

 -->

| # | Decision | Notes |
|---|---|---|
| D1 | Project name | "AquaLink" is a placeholder chosen to parallel GateLink. Alternatives: WellLink, WaterLink, HydroLink |
| D2 | Platform confirmation | StamPLC vs. bare ESP32-S3 + discrete DIN modules vs. Kincony-class board. Depends on how much the enclosure/DIN/UI polish is worth vs. I/O flexibility |
| D3 | Firmware approach | Custom C++/MQTT (recommended, matches GateLink) vs. ESPHome. Note StamPLC needs custom ESPHome components regardless |
| D4 | Viqua dry-contact independent sense | Needs a wiring approach that senses contact state without breaking the series interlock — likely a separate 12 V sense leg across the contact into a DI. Requires confirming the Viqua contact's rating and whether it is dry or referenced |
| D5 | Filter model exponent `n` | Fit per-installation, or pin to a constant (1.9?) and fit only K. Fitting both needs a wider range of observed flows |
| D6 | Automatic protective valve closure | Which conditions, if any, should auto-close the valve vs. alert only: high ΔP, leak detection, away mode, UPS shed. Recommend: UPS shed and away-mode leak = auto-close; high ΔP = alert only |
| D7 | Pump current sensing device | CT + ADC (current only) vs. 240 V-capable Modbus meter (current, power, energy). Requires confirming pump voltage, phase, and breaker size |
| D8 | UPS integration path | NUT on the HA host via USB (recommended) vs. any attempt at direct controller-side UPS communication. Requires confirming the PST5's data port type |
| D9 | Fate of Z-Wave switch and Zen17 | Remove entirely vs. leave installed as a redundant/manual path. Affects Phase 3 and rollback |
| D10 | Line size, flow meter selection, and plumbing work | Determines meter model, straight-pipe requirements, and whether a plumber is needed |
| D11 | OTA updates | GateLink said no OTA. This device is indoors and always networked — worth revisiting |
| D12 | Data retention strategy | How much high-rate data to keep on SD, for how long, and whether any of it should reach HA's recorder or an external time-series store |

---

## 14. Third-party components and licenses

To be completed as dependencies are selected. Expected candidates:

| Component | Purpose | License |
|---|---|---|
| M5StamPLC | Board support | TBD (confirm) |
| M5Unified | Display/buttons | MIT (confirm) |
| Adafruit ADS1X15 or equivalent | ADC driver | BSD (confirm) |
| PubSubClient / AsyncMqttClient | MQTT | MIT (confirm) |
| ArduinoJson | Payload encode/decode | MIT |
| Modbus RTU library | Energy meter | TBD, per D7 |
| ESP-IDF / Arduino-ESP32 | Framework | Apache 2.0 / LGPL |

---

## 15. Open questions for the next revision

1. What is the well pump's voltage, phase, and horsepower/FLA? (Drives D7 and all current
   thresholds.)
2. What is the rated cartridge capacity in gallons, and the manufacturer's replacement ΔP
   guidance, for the D4+ filters in use?
3. What is the plumbing line size and is there a suitable straight run for a flow meter downstream
   of the valve?
4. What is the current 12 V supply's rating, and does the MSV00039's inrush leave headroom for
   powering the controller from it?
5. Does the Viqua D4+ expose anything beyond the dry contact — a serial or status output worth
   reading?
6. Is the mechanical pressure switch's cut-in/cut-out known (e.g. 40/60), and is it worth
   documenting as a config constant for the diagnostics in §5.6?

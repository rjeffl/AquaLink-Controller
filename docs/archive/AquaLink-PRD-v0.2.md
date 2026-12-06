# AquaLink — Water System Controller PRD

**Version:** 0.2
**Date:** 2026-08-03
**Supersedes:** v0.1 (2026-08-02)
**Status:** Draft for review

> **Changes from v0.1.** Flow measurement moved out of firmware to a Droplet ultrasonic sensor
> read by Home Assistant; filter analytics relocated to HA with it (§4.2, §5.3). Analog front end
> changed from an ADS1115 breakout to a DIN-rail Modbus analog input module for a solder-free
> panel (§6.2). Viqua interlock wiring order reversed so the NC sense stays valid, and the
> dry-contact fault is now latching with physical-button clear only (§5.4). Pump monitoring
> re-prioritized toward fast current capture over energy logging (§5.6, §6.4). Yard hydrant
> discovered upstream of the tank, which required rewriting the leak logic (§5.8). Phasing
> restructured to deliver parity first (§12). Proposed BOM added (§13).

---

## 1. Overview

### 1.1 Summary

AquaLink is an ESP32-based controller that consolidates monitoring and control of the household
well water system: well pump activity, cartridge filtration, UV disinfection, and the downstream
shutoff valve. It replaces a Z-Wave switch, a Zooz Zen17, a Mimo2+, and the Indigo scripts that
tie them together with one purpose-built device that runs its safety logic locally and publishes
state to Home Assistant over MQTT.

The name AquaLink is adopted for this project. "WellLink" is reserved for a possible future
project sited at the well itself.

### 1.2 Goals

| # | Goal |
|---|------|
| G1 | Consolidate water-system I/O onto one controller, retiring the Zen17, Z-Wave switch, and Mimo2+ |
| G2 | Run all safety-critical logic locally; degrade gracefully without HA, MQTT, or Wi-Fi |
| G3 | Sample pressure fast enough to characterize pump cycles, drawdown, and filter ΔP |
| G4 | Derive a defensible filter-fouling metric based on time and flow-normalized ΔP |
| G5 | Monitor real pump current, with enough time resolution to see start-transient behavior |
| G6 | Detect pump, tank, and leak faults that are currently invisible |
| G7 | Reduce this subsystem's dependency on the Indigo automation server |
| G8 | Preserve and strengthen the fail-safe behavior of the UV interlock |

### 1.3 Non-goals (v1)

- Replacing the mechanical pressure switch or switching the well pump.
- Water quality sensing.
- Automated response to leak conditions beyond alerting (see §5.9).
- Battery-backed operation beyond the existing UPS.
- Flow measurement in firmware (see §4.2).

---

## 2. Existing system (as-is)

### 2.1 Water path

```
                  ┌── yard hydrant (unfiltered, no metering)
                  │
Well pump ────────┤
 (3-wire sub,     │
  control box     └── pressure tank tee ──┬── drain valve
  at well)             WX-202, 20 gal     │
                       precharge 38 psi   │
                                          ▼
                                        [P1]
                                          │
                                   Pentek DGD-2501-20  (sediment)
                                          │
                                   3" SS nipple  (no tap available)
                                          │
                                   Pentek EPM-20BB   (carbon block)
                                          │
                                        [P2]
                                          │
                                    Viqua D4+ UV
                                          │
                                   Motorized valve (MSV00039)
                                          │
                                  13" vertical 3/4" PEX ── [Droplet]
                                          │
                                        House
```

Pump control is by a Square D Pumptrol 9013FSG2M4 pressure switch set 40/60, with a 10 psi
low-pressure cutoff that latches out and requires manual reset.

### 2.2 Components

| Component | Detail |
|---|---|
| Well pump | 3-wire submersible, 3/4–1 hp, 240 V split phase, 20 A 2-pole breaker, control/start box at well |
| Pressure switch | Square D Pumptrol 9013FSG2M4, set 40/60, 10 psi low-pressure cutoff (manual reset) |
| Pressure tank | Amtrol WellXTrol WX-202, 20 gal nominal, 38 psi precharge |
| Yard hydrant | Unfiltered branch between pump and tank |
| Drain valve | At the pressure tank tee |
| Filter 1 | Pentek DGD-2501-20, dual-gradient sediment, 20" BB |
| Filter 2 | Pentek EPM-20BB, carbon block, 20" BB |
| Inter-filter | 3" stainless nipple — no pressure tap possible |
| UV | Viqua D4+, dry contact with NO / COM / NC (see manual 520351-R RevD §4.6) |
| P1 | Honeywell MIPAN2XX100PSAAX, pre-filter, 0.5–4.5 V ratiometric, 0–100 psi |
| P2 | Honeywell MIPAN2XX100PSAAX, post-filter / pre-UV, same |
| Transducer supply | Dedicated 5 V supply |
| Valve | U.S. Solid MSV00039, 12 V open / 0 V closed, ~5 W |
| UPS | Liebert PST5, 350 VA, on a generator-backed circuit |
| Generator | Whole-home standby; starts, warms, and transfers critical circuits in 15–30 s |
| Observed filter life | ~6 months in practice |
| Observed pump output | ≤ ~5 gpm; tank buffers short high-demand draws |

### 2.3 What gets retired

The Z-Wave switch and Zooz Zen17 are repurposed elsewhere. The Mimo2+ ADC sampling of P1/P2 is
retired. The pump current switch is retained temporarily on a spare DI for commissioning
cross-validation, then freed.

### 2.4 Behavior to preserve

**R-LEGACY-1.** The UV interlock remains a *hardware* series interlock. The Viqua dry contact
stays physically in series with the valve's 12 V feed, so the valve cannot be held open by
firmware when the UV is not ready. Firmware may close the valve; it may never override the lamp
interlock.

**R-LEGACY-2.** Loss of controller power results in a closed valve (inherent — the valve closes
when 12 V is removed).

**R-LEGACY-3.** "Valve relay commanded closed but no 12 V sensed at the valve" remains a detected
and reported fault. With independent UV sensing (§5.4) this condition becomes unambiguous: it now
means a *valve circuit* fault specifically, rather than an unresolved mix of UV and wiring causes.

---

## 3. Scope

### 3.1 In scope — AquaLink firmware

Viqua AC power control; valve 12 V control and valve-power sense; independent Viqua dry-contact
sense; high-rate dual pressure acquisition and derived pressure metrics; pump current monitoring
and cycle analytics; pressure-decay leak detection; low-pressure-cutoff warning; mains-present
sense and UPS ride-through behavior; local control logic with autonomous fail-safe; local display,
buttons, and physical fault clear; MQTT with HA Discovery.

### 3.2 In scope — Home Assistant

Flow rate and volume via Droplet; filter fouling model and service-life tracking; consumption
trending; flow-based leak detection; tank drawdown trending; home/away relay from Indigo; yard
hydrant toggle; notifications; dashboards; long-term history.

### 3.3 Deferred / future

Pump energy and power-factor logging (§6.4 option B); leak-sensor inputs on spare DIs; UPS battery
telemetry via NUT; second-stage or point-of-use filter monitoring; HVAC and other roadmap
projects.

---

## 4. Architecture

### 4.1 Topology

```
  ┌───────────────── AquaLink (StamPLC / ESP32-S3) ─────────────────┐
  │                                                                 │
  │  Relay 1 ──────────────────► Viqua AC power                     │
  │  Relay 2 ──────────────────► Valve 12 V (in series w/ Viqua NO)  │
  │  DI 1    ◄────────────────── 12 V present at valve              │
  │  DI 2    ◄────────────────── Viqua NC ("UV not ready")          │
  │  DI 3    ◄────────────────── Mains present (gen-backed circuit) │
  │  DI 4    ◄────────────────── Legacy pump current switch (temp)  │
  │                                                                 │
  │  PWR-485 ◄──► Modbus analog input module                        │
  │                 AI1  P1   (0–5 V)                               │
  │                 AI2  P2   (0–5 V)                               │
  │                 AI3  5 V rail reference                         │
  │                 AI4  Pump current transducer                    │
  │                                                                 │
  │  Display / 3 buttons ─────► local status + physical fault clear │
  └──────────────────────────┬──────────────────────────────────────┘
                             │ Wi-Fi / MQTT
                             ▼
                      Mosquitto broker
                             │
                             ▼
                   ┌─── Home Assistant ───┐
                   │  Droplet (local push)│──► flow rate, volume
                   │  Filter model        │
                   │  Consumption trends  │
                   │  Drawdown trending   │
                   │  Notifications       │
                   └──────────┬───────────┘
                              │ HA bridge plugin
                              ▼
                    Indigo (home/away master)
```

### 4.2 Division of responsibility

The split follows a single rule: **anything protective lives in firmware and needs no network;
anything analytical lives in HA and may.**

| Domain | Owner | Consequence of loss |
|---|---|---|
| UV interlock, valve fail-safe, latched faults | Firmware | None — hardware interlock persists |
| Pressure acquisition and decay detection | Firmware | None |
| Pump current, cycle detection, dry-run alarms | Firmware | None |
| Mains sense and UPS shed | Firmware | None |
| Flow rate and volume | Droplet → HA | Analytics pause; no safety impact |
| Filter fouling model and service life | HA | Trend gap; no safety impact |
| Consumption trending, drawdown history | HA | Trend gap |
| Home/away state | Indigo → HA → MQTT | Firmware falls back to "home" (conservative) |

This is the reason the Droplet dependency is acceptable: it sits entirely on the analytical side.
If Droplet, HA, or the network fails, the water system continues to operate safely and only the
reporting degrades.

### 4.3 Control authority model

1. **Hardware interlock** — Viqua contact in series with valve power. Not overridable.
2. **Local firmware logic** — protective actions, safe defaults, latched faults. Network-independent.
3. **Home Assistant** — presentation, analytics, long-horizon automation, notifications. Advisory
   only. Loss of HA must not change the physical state of the system.

### 4.4 Platform

**M5Stack StamPLC** (Stamp-S3A / ESP32-S3): 8 opto-isolated DI at 5–36 V, 4 relays rated 5 A at
250 VAC / 28 VDC, PWR-485 and PWR-CAN, 2× Grove, GPIO.EXT, 1.14" 135×240 display, 3 user buttons,
buzzer, microSD, RTC, onboard LM75 and INA226, 6–36 V DC input, DIN rail mount.

Selected for the enclosure, DIN mounting, screw terminals, built-in isolation and relays, wide
input supply, and on-device UI. Two known constraints shape the design:

- **No native analog inputs** — the DI channels are opto-isolated digital only. Analog acquisition
  goes to an external module (§6.2).
- **DI channels are read through an I²C expander**, so they are polled rather than
  interrupt-driven. Acceptable for slow states; unsuitable for pulse counting. This no longer
  matters now that flow measurement has left the firmware.

### 4.5 Firmware approach

Custom C++ (Arduino / ESP-IDF via PlatformIO), acting as its own MQTT client with HA Discovery —
consistent with GateLink, for observability, reuse of the existing Mosquitto broker, and codebase
symmetry. ESPHome was considered and set aside: the stateful interlock and fault-latching logic is
awkward in YAML, and StamPLC would need custom ESPHome components for its expander and power
chips regardless.

---

## 5. Functional requirements — firmware

### 5.1 Pressure acquisition

**FR-P1.** Acquire P1 and P2 continuously at a configurable rate, default **10 Hz**, over Modbus
RTU from the analog input module. See §6.2 — the selected module's aggregate update rate is a
gating specification.

**FR-P2.** The MIPAN2XX transducers are ratiometric to their 5 V supply. A third analog channel
monitors that rail, and all conversions are computed against the measured rail rather than an
assumed 5.000 V.

**FR-P3.** Convert using `psi = 100 × (Vout/Vsupply − 0.10) / 0.80`, with per-channel offset and
span calibration constants in NVS.

**FR-P4.** Flag sensor faults on `Vout/Vsupply < 0.05` (open or short to ground) or `> 0.95`
(short to supply) sustained beyond 1 s; mark that channel invalid.

**FR-P5.** Maintain rolling per-channel statistics over a configurable window (default 10 s):
instantaneous, mean, min, max, and slope in psi/s.

**FR-P6.** Compute **ΔP = P1 − P2** per sample plus its rolling mean.

**FR-P7. Zero-flow auto-zero.** When pressures are stable and no draw is in progress for a
configurable dwell (default 60 s), true ΔP across the housings is ≈ 0. Record the measured ΔP as a
*differential offset* and subtract it thereafter. Maintain a rolling median of the last N
auto-zero events (default 20) rather than trusting a single sample. Publish the current offset —
drift in it is itself a sensor-aging diagnostic.

> Each transducer is ±1–2 % FS, or ±1–2 psi, which is the same order as the ΔP being trended.
> Offset cancellation is what makes the filter model viable at all.

**FR-P8.** Publish at reduced rate: 1 Hz while a draw is in progress, otherwise on-change with a
0.5 psi deadband and a 60 s heartbeat.

**FR-P9. Low-pressure cutoff warning.** The 9013FSG2M4 latches out below 10 psi and requires
manual reset at the switch. Publish a **warning** when P1 falls below a configurable threshold
(default 15 psi) and a **latched alarm** when P1 falls below 12 psi, on the reasoning that
advance notice is worth far more than after-the-fact notification. Detect the tripped state as
P1 below cutoff with no pump current for longer than a debounce (default 60 s).

**FR-P10. System curve capture.** Log paired (draw magnitude, pressure sag) observations so the
relationship between household usage and pressure loss at specific fixtures can be characterized
over time. Reporting is in HA (§5.10); firmware only supplies timestamped pressure at rate.

### 5.2 Flow

**FR-FL1.** Flow rate and volume are supplied by a Droplet clamp-on ultrasonic sensor via its
local-push Home Assistant integration. AquaLink firmware does not measure flow.

**FR-FL2.** Firmware may subscribe to an HA-published MQTT flow topic for annotation and for
gating the auto-zero of FR-P7. No protective behavior may depend on it.

**FR-FL3.** Droplet reports volume as point-to-point deltas; cumulative totals are accumulated in
HA (§5.10), not in firmware NVS.

**FR-FL4.** Droplet sits downstream of the valve on the 13" vertical PEX span, with no live
branches between the filters and that point. Metered flow therefore equals filter flow exactly.
The yard hydrant, being upstream of the tank, is unmetered by design (§5.8).

### 5.3 Filter condition

Filter analytics run in Home Assistant (§5.10). Firmware supplies the pressure side.

**FR-FC1.** Firmware publishes ΔP, the differential offset, and per-channel validity at the rates
in FR-P8, tagged with timestamps sufficient for HA to pair them against Droplet flow.

**FR-FC2.** Firmware publishes a qualifying-sample flag: true when flow is above a minimum
threshold and both pressures are stable, indicating the sample is usable for curve fitting.

### 5.4 UV system control

**FR-UV1.** Control Viqua AC power via Relay 1.

**FR-UV2. Interlock wiring order.** The 12 V feed goes **first** to the Viqua COM; NO feeds the
AquaLink valve relay, which feeds the valve; NC feeds DI 2.

```
12 V ──► Viqua COM ──┬── NO ──► AquaLink Relay 2 ──► Valve
                     └── NC ──► DI 2  ("UV not ready")
```

This preserves the series interlock exactly — both contacts must still be closed for the valve to
open — while keeping the NC sense live regardless of the AquaLink relay's state. The reverse order
would leave NC dead whenever AquaLink had commanded the valve shut, falsely reporting "UV ready."
NC drives only a DI optocoupler at a few mA, so Viqua contact ratings are not a concern on that
leg.

**FR-UV3. Warm-up.** After commanding UV power on, the valve shall not open until the Viqua
reports ready via DI 2, subject to a maximum warm-up timeout (default 300 s). Reaching the timeout
without a ready indication is a fault per FR-UV6.

**FR-UV4.** Enforce minimum UV on-time and off-time (defaults 15 min and 5 min) to prevent
lamp-life-shortening cycling from automation churn.

**FR-UV5.** Track UV lamp hours and days since replacement; warn at 11 months, alarm at 12 months
or the manufacturer interval. Provide a "lamp replaced" reset.

**FR-UV6. Latched UV fault.** This is the central safety behavior of the system.

*Fault condition:* UV power is commanded **on**, the warm-up window has elapsed, and DI 2
indicates not-ready.

*Response:* de-energize Relay 2 immediately, latch the fault, raise an alert, and **hold the valve
closed until a human clears it**.

*Exclusions:* no fault is raised when UV power is commanded off (a not-ready indication is
expected), nor during the warm-up window (state is `warming`, not `fault`).

*Clearing:* the latch clears **only by physical button press on the AquaLink panel**. It is not
clearable over MQTT, from HA, or from the phone app.

> Rationale, recorded deliberately: a Viqua error outside a power transition means a lamp or
> controller problem that requires reading the Viqua's own LCD to diagnose. Requiring physical
> presence guarantees someone has stood in front of the unit. **The accepted consequence is that a
> transient lamp-low event at 2 AM leaves the house without water until someone walks to the
> panel.** This is a deliberate trade of availability for potable-water safety, and it is a change
> from the current system, which would silently self-recover.

**FR-UV7.** Latched-fault state must survive reboot. On boot with a stored latch, the valve stays
closed and the fault remains displayed.

### 5.5 Valve control

**FR-V1.** Control the valve's 12 V feed via Relay 2, downstream of the Viqua NO contact.

**FR-V2.** Sense 12 V presence at the valve on DI 1.

**FR-V3.** Model valve state as `open`, `closed`, `opening`, `closing`, `fault`, using the 12 V
sense plus a configurable travel time (default 15 s).

**FR-V4.** Default on boot is **closed**, pending UV-ready and interlock validation. Never restore
an open valve without revalidating.

**FR-V5.** Commanded modes: `auto`, `force_closed`, `open_request`. There is no force-open —
opening always requires the interlock.

**FR-V6.** Rate-limit valve transitions (minimum dwell, default 30 s).

**FR-V7. Valve circuit fault.** Relay 2 commanded closed, DI 2 indicating UV ready, and DI 1
showing no 12 V for longer than a debounce (default 5 s) is a valve circuit fault — latched,
distinct from the UV fault, and clearable from the panel.

### 5.6 Well pump monitoring

Priority is **pump and control-box condition over energy accounting.** The 3-wire submersible's
control box contains a start capacitor and start relay, and those are the wear items. Their
degradation appears as a stretched or repeated start-current transient lasting a few hundred
milliseconds — invisible to a 1 Hz energy meter. Time resolution therefore outranks measurement
richness.

**FR-WP1.** Monitor pump current via a split-core CT feeding an RMS current transducer into an
analog channel, sampled at a configurable rate, default **20 Hz**, target minimum 10 Hz.

**FR-WP2.** Derive pump on/off from a current threshold with hysteresis and debounce, replacing
the legacy current switch. Retain the switch on DI 4 through commissioning for cross-validation.

**FR-WP3. Start transient capture.** On each pump start, capture the current envelope at full
rate for a configurable window (default 2 s) and record: peak current, time to fall below a
configurable multiple of running current, and whether more than one surge occurred. Learn the
normal profile over the first N healthy starts.

**FR-WP4. Control box degradation alert.** Alert when start-transient duration exceeds the learned
baseline by a configurable margin (default 2×), when repeated surges appear within a single start,
or when the trend in start duration rises monotonically over a configurable number of cycles.

**FR-WP5.** Per pump cycle, record start time, run duration, mean and peak running current,
pressure at start and end, pressure rise rate, and the start-transient metrics.

**FR-WP6.** Maintain cycles today, cycles per hour rolling, total run hours, total starts, mean
cycle duration, and duty cycle.

**FR-WP7. Short-cycle detection.** Alert when cycles per hour during sustained draw exceeds a
threshold (default 10/hr) or mean cycle duration falls below a threshold (default 30 s) — the
signature of a waterlogged tank or failed bladder.

**FR-WP8. Dry-run / loss-of-prime.** Alert when running current falls significantly below the
learned band (default < 60 %), or when a run exceeds a maximum expected duration (default 15 min)
without P1 reaching cutout.

**FR-WP9. Overload / locked rotor.** Alert on current above a configurable multiple of learned
running current (default 1.4×) sustained beyond the start window.

**FR-WP10.** All pump conditions are **alarm-only**. AquaLink does not switch the pump.

### 5.7 Power and environment

**FR-PW1.** Sense mains presence on DI 3, fed from a small DC supply on a non-UPS outlet of the
generator-backed circuit.

**FR-PW2.** Because the generator transfers within 15–30 s, mains absence beyond a configurable
window (default 45 s) means **the generator failed to pick up**, not merely that utility power is
out. Alert with that specific meaning.

**FR-PW3.** Discrimination between a utility outage and a generator failure is **out of scope for
AquaLink** — there is no non-backed outlet nearby, and HA already has visibility of other modules
around the house. HA correlates.

**FR-PW4. UPS shed.** The PST5 is a 350 VA unit intended for sub-minute bridging. On mains absence
beyond a configurable shed delay (default 45 s, tuned to sit just past expected generator
transfer), command the valve closed and cut UV power so the system reaches a known state before
the UPS is exhausted. Record the reason so recovery is clean.

**FR-PW5.** On mains restore, run a defined recovery: verify sensors, power UV, await ready, then
return the valve to `auto`. A latched fault from §5.4 blocks recovery.

**FR-PW6. Passive UPS health.** Time every ride-through — how long the UPS carried the load before
mains returned or shed fired — and publish the trend. A declining ride-through is battery aging,
which gives the advance warning that walking in on a sounding UPS alarm does not. This requires no
additional hardware.

**FR-PW7.** Publish enclosure temperature (LM75) and controller supply voltage and current
(INA226). Alert below a freeze-risk threshold (default 40 °F).

### 5.8 Leak and anomaly detection

The yard hydrant tees in **upstream of the pressure tank**, so it draws water that never reaches
the filters, the valve, or Droplet. There is also a drain valve at the tank tee. The consequence
is that **pump run with zero metered flow is a legitimate operating state**, and the naive rule
"pump running and no flow means a leak" is wrong.

**FR-D1. Unmetered draw state.** Publish an `unmetered_draw` state when pump current is present
and HA reports no flow. This is a *state*, not an alarm. Its possible causes are yard hydrant use,
the drain valve left open, a leak between pump and filters, or a failing foot valve.

**FR-D2. Hydrant suppression.** Subscribe to a `hydrant_in_use` toggle published by HA (exposed as
a button in the phone app). While set, `unmetered_draw` is expected and does not escalate. The
toggle shall auto-expire after a configurable period (default 4 hours) so it cannot be left on
indefinitely.

**FR-D3. Unmetered draw escalation.** Escalate `unmetered_draw` to an alert when it persists
beyond a configurable duration without the hydrant toggle set (default 20 min), or when it occurs
at all during a quiet window or while away.

**FR-D4. Passive pressure decay.** While home, monitor decay passively — valve open, no measured
flow, no pump running, and pressure falling faster than a configurable rate indicates a leak
upstream of Droplet, which includes buried yard lines and foot-valve backflow. **No active test is
run while the house is occupied**; the controller never closes the valve at night to test.

**FR-D5. Away decay test.** During away shutdown (§5.9) the system is static — valve closed, UV
off, pump breaker off — which makes decay measurement clean and unambiguous. Record the decay
curve and alert on decay exceeding a baseline established during commissioning.

**FR-D6. System health summary.** Publish one roll-up state (`ok`, `attention`, `fault`) with a
human-readable reason, so HA drives one notification rather than twenty.

**FR-D7.** All alerts are latched with timestamps, individually acknowledgeable, and rate-limited.
Latched *safety* faults (§5.4, §5.5) require the physical panel button; informational alerts may
be acknowledged from HA.

### 5.9 Home / away

**FR-HA1.** Indigo remains the master of home/away state for the foreseeable future, given the
existing scripting investment there. Indigo's state is reflected into HA via the existing bridge
plugin, and HA publishes it to MQTT for AquaLink and other consumers.

**FR-HA2.** If home/away state is stale or unavailable, firmware assumes **home** — the
conservative default, since it enables only passive monitoring.

**FR-HA3. Away shutdown is guided, not automatic.** For away periods over 24 hours the established
practice is a full manual shutdown. AquaLink supports this with a guided sequence: close the
valve, cut UV power, then prompt for the well pump breaker, confirming each step. It does not
perform this autonomously on an away signal.

**FR-HA4. Away return is guided.** On return, a reverse sequence confirms the breaker is on,
powers UV, awaits ready, and returns the valve to `auto`, presenting the decay-test result
gathered during the away period.

### 5.10 Home Assistant analytics

**FR-HA5. Volume accumulation.** Droplet's point-to-point deltas are accumulated into `utility_meter`
helpers: gallons since filter change, since lamp change, daily, monthly, lifetime.

**FR-HA6. Filter fouling model.** Filter ΔP follows approximately `ΔP = K · Q^n`. HA collects
(flow, ΔP) pairs during qualifying steady flow per FR-FC2, maintains an estimate of **K**, and
reports **ΔP normalized to a reference flow** (default 3 gpm, chosen to sit within commonly
observed draws given the pump's ~5 gpm ceiling).

**FR-HA7.** `n` is measured once at commissioning with clean cartridges by stepping through
several flow rates, then held fixed while only `K` is tracked. Fitting both continuously is
noisier and needs a wider flow spread than this system produces. Because the two cartridges are in
series with no tap between them, ΔP is aggregate; in practice the sediment filter dominates the
rise.

**FR-HA8. Filter service life.** Two limits, no gallons threshold — the cartridges have no
meaningful flow-rated capacity and life is driven by sediment load:
- **Time:** days since replacement against a configurable interval, default 180 days per observed
  practice.
- **Pressure:** normalized ΔP against a replacement threshold.

Consumption volume is recorded and trended for context, not as a limit.

**FR-HA9. Tank drawdown.** Volume delivered to the house between pump cut-out and the next cut-in
is the tank drawdown. Compute it from Droplet volume across that interval, valid only when
`unmetered_draw` was not asserted. Baseline at commissioning and trend it — a steady decline
indicates precharge loss or a failing bladder, caught well before short cycling appears.

**FR-HA10. Flow-based leak detection.** Continuous-flow alerting (default > 0.5 gpm for 30 min)
and quiet-window micro-leak detection using Droplet's low-flow sensitivity, which resolves far
smaller flows than an inline turbine meter would.

**FR-HA11. Consumption and pressure-sag trending.** Trend household consumption over time, and
correlate draw against pressure sag to characterize the system curve at specific fixtures.

---

## 6. Hardware design

### 6.1 I/O allocation

| Channel | Assignment | Notes |
|---|---|---|
| Relay 1 | Viqua AC power | 120 VAC |
| Relay 2 | Valve 12 V | Downstream of Viqua NO |
| Relay 3 | Spare | Reserved |
| Relay 4 | Spare | Reserved |
| DI 1 | 12 V present at valve | Within 5–36 V DI range |
| DI 2 | Viqua NC — "UV not ready" | Always live per FR-UV2 |
| DI 3 | Mains present | Generator-backed, non-UPS outlet |
| DI 4 | Legacy pump current switch | Commissioning cross-check, then spare |
| DI 5–8 | Spare | Leak sensors, float switch, second valve |
| PWR-485 | Modbus analog input module | See §6.2 |
| GPIO.EXT | Reserved | Freed by moving flow to Droplet; fallback fast-ADC path per §6.4 |
| Button (panel) | Physical fault clear | Required by FR-UV6 |

### 6.2 Analog front end

A **DIN-rail Modbus RTU analog input module** on the PWR-485 bus, replacing the ADS1115 breakout
specified in v0.1. Rationale: screw terminals throughout, DIN mounting, isolation, and no soldered
pigtails fanning across the panel. The 0–5 V input range accepts the 0.5–4.5 V transducers
**directly with no divider**, which also removes the resistor-matching requirement.

Resolution trade, examined and accepted: 12-bit over 0–5 V is roughly 0.03 psi per count, with
typical module accuracy near 0.25 % FS. The transducers are ±1–2 % FS, so the sensors remain the
dominant error by a wide margin, and the differential auto-zero of FR-P7 cancels the offset
component of module error.

Channel assignment:

| Ch | Signal | Range |
|---|---|---|
| AI1 | P1 | 0–5 V |
| AI2 | P2 | 0–5 V |
| AI3 | 5 V supply rail reference | 0–10 V — the rail sits at the top of a 0–5 V range and may exceed it |
| AI4 | Pump current transducer | 4–20 mA or 0–10 V per §6.4 |

**Selection criteria — verify before purchase:**

1. **Aggregate update rate ≥ 10 Hz across four channels**, ideally 20 Hz. This is the gating spec.
   Some modules specify 10 Hz *per channel*, which multiplexes down. If no candidate meets it, the
   fallback is the ADS1115 path from v0.1 for pressure, accepting the wiring penalty.
2. Per-channel range configuration (needed for the mixed 0–5 V / 0–10 V assignment above).
3. Isolation between analog inputs, supply, and RS485.
4. Screw terminals, DIN mount, documented Modbus register map.
5. Supply voltage compatible with the panel (many are 24 VDC).

**RISK-1:** module update rate is the single largest unknown in this design. Confirm from the
datasheet, and confirm empirically on the bench before committing to Phase 1.

### 6.3 RS485 bus

The PWR-485 bus carries the analog input module and, if added later, an energy meter. Distinct
slave addresses, 115200 baud target, termination at the physical ends. Polling budget must be
verified against FR-P1 and FR-WP1 rates together.

### 6.4 Pump current sensing

Given the priority reversal toward pump condition over energy accounting:

**Option A — selected for v1.** Split-core CT around one hot leg of the pump feed, into a
DIN-mount RMS current transducer with a 4–20 mA or 0–10 V output, landing on AI4. Sampled at 20 Hz,
this captures the start-transient envelope required by FR-WP3. Current only — no voltage, power
factor, or energy.

**Option B — deferred.** A DIN Modbus energy meter (Eastron SDM120CTM, or SDM630MCT-ETL which is
ETL listed by Intertek and handles single-phase three-wire; IAMMETER WEM3080T is a third path
purpose-built for US split-phase with its own HA integration). Adds true RMS voltage, real power,
power factor, and kWh. Polled at 1–2 Hz it cannot see start transients, so it complements rather
than replaces Option A. Can be added to the same RS485 bus at any time.

**Fallback for transient capture.** If the analog module cannot sustain 20 Hz on AI4 alongside the
pressure channels, route the current transducer's output to a StampS3 native ADC pin via GPIO.EXT.
The ESP32 SAR ADC is nonlinear, but start-transient detection depends on *timing and envelope
shape*, not absolute accuracy, so its weaknesses are tolerable in that specific role.

CT sizing: a 3/4–1 hp 240 V submersible draws roughly 5–8 A running, with a start surge several
times that. A 20–30 A CT keeps running current in a usable part of the range while leaving
headroom for the surge.

### 6.5 Enclosure and installation

- DIN rail in an enclosure adjacent to the existing Viqua and valve wiring.
- **All external connections land on screw terminals.** No soldered pigtails crossing the panel.
- Mains conductors physically segregated from sensor wiring; shielding where runs parallel power.
- AquaLink is powered from the existing UPS — it must survive the outage it reports on. The
  mains-sense supply must be on a non-UPS outlet.
- Controller supply: 12 V from the existing supply if it has headroom, or a dedicated supply.
  Verify the 12 V supply's rating against valve inrush plus controller plus the analog module.

---

## 7. Software design

### 7.1 Structure

```
src/
  main.cpp              — setup, task creation
  config/               — compile-time defaults, NVS-backed runtime config
  hal/                  — StamPLC abstraction (relays, DI, display, buttons, RTC, INA226)
  comms/
    modbus.cpp          — RS485 master, analog module driver, polling scheduler
    mqtt.cpp            — connection, LWT, publish throttling
    discovery.cpp       — HA MQTT Discovery payloads
    commands.cpp        — inbound command handling and validation
  sensors/
    pressure.cpp        — scaling, ratiometric correction, filtering, auto-zero
    pump.cpp            — current, cycle detection, start-transient capture
    power.cpp           — mains sense, ride-through timing
  logic/
    interlock.cpp       — UV/valve state machine, latched faults
    diagnostics.cpp     — pump, tank, decay, unmetered-draw rules
    scheduler.cpp       — dwell, min on/off, timeouts
  ui/
    display.cpp         — status pages
    buttons.cpp         — local actions, physical fault clear
  storage/
    nvs_store.cpp       — config, calibration, latched fault state
    sdlog.cpp           — event log, high-rate capture
```

### 7.2 Tasking

| Task | Rate | Responsibility |
|---|---|---|
| `sample` | 10–20 Hz | Modbus polling, DI read; timing-critical; never blocks on network |
| `logic` | 2 Hz | State machines, interlocks, diagnostics, alert evaluation |
| `comms` | event / 1 Hz | MQTT publish and subscribe, Wi-Fi supervision |
| `ui` | 10 Hz | Display and buttons |
| `store` | 1/min | Throttled NVS commits, SD logging |

**Hard rule:** the `logic` task never blocks on network I/O. Comms failures are observed as state
flags.

### 7.3 Autonomy

**FR-A1.** All protective behavior executes with Wi-Fi and MQTT down.
**FR-A2.** On MQTT loss, continue locally, buffer events to SD, publish a summary on reconnect —
not a full replay of high-rate data.
**FR-A3.** MQTT LWT marks the device offline; every entity uses availability topics.
**FR-A4.** Hardware watchdog enabled; a firmware fault reboots to safe defaults — valve closed,
latched faults preserved.
**FR-A5.** Inbound commands are validated and range-checked; malformed commands are rejected and
logged, never partially applied.
**FR-A6.** No inbound command may clear a latched safety fault (§5.4, §5.5).

### 7.4 Time

RX8130CE RTC across reboots, NTP when available. Service-life and cycle analytics track monotonic
elapsed time independently of wall clock so an NTP step cannot corrupt totals.

---

## 8. MQTT and Home Assistant integration

### 8.1 Topics

Base: `aqualink/<device_id>/`

| Topic | Direction | Content |
|---|---|---|
| `status` | pub, LWT, retained | `online` / `offline` |
| `state/pressure` | pub | P1, P2, ΔP, offset, validity, qualifying flag |
| `state/pump` | pub | on/off, current, cycle stats, start-transient metrics |
| `state/uv` | pub | power state, ready, lamp hours, latched fault |
| `state/valve` | pub | state, mode, 12 V sense |
| `state/power` | pub | mains present, ride-through history, enclosure temp, supply V/I |
| `state/anomaly` | pub | unmetered draw, decay rate, low-pressure warning |
| `state/health` | pub, retained | roll-up, active alerts, reasons |
| `cmd/uv` | sub | `on` / `off` / `auto` |
| `cmd/valve` | sub | `auto` / `closed` / `open_request` |
| `cmd/hydrant` | sub | `on` / `off` — expires per FR-D2 |
| `cmd/away` | sub | Advisory state from Indigo via HA |
| `cmd/service` | sub | `lamp_replaced`, `ack_info_alerts`, `reset_baseline` |
| `cmd/config` | sub | Validated runtime configuration |
| `sub/flow` | sub | Flow rate republished by HA from Droplet |
| `config/...` | pub, retained | HA Discovery payloads |

Payloads are JSON; Discovery uses a single device entry so all entities group under one HA device.

### 8.2 Entity conventions

**FR-M1.** Use native HA device classes and units — `pressure`/psi, `current`/A,
`temperature`/°F, `water`/gal with `state_class: total_increasing` — so statistics and the water
dashboard work without templating.

**FR-M2.** Binary sensors for pump running, mains present, UV ready, valve open, unmetered draw,
and each latched fault. Switches for UV power. Buttons for hydrant toggle and service actions.
Numbers for user-adjustable thresholds.

**FR-M3.** Latched safety faults appear in HA as **read-only** — visible, alertable, not
clearable. The clear is physical only.

**FR-M4.** High-rate pressure is not streamed to HA. HA receives the FR-P8 stream; full-rate data
stays on the device and on SD.

### 8.3 Where the analytics run — D13

The filter model needs a least-squares fit, which Jinja templates cannot do. Options: pyscript or
AppDaemon (familiar territory given the embedded Python already written for Indigo), a custom
component, or a scheduled external job reading from HA's database. **Proposed:** HA logs paired
(flow, ΔP) samples during qualifying flow, and the fit runs as a scheduled pyscript job. This
keeps the model iterable without touching firmware or HA internals — which matters, since the
model's constants will be refined over the first year of data.

---

## 9. Local UI

**FR-UI1.** Display pages via the three buttons: summary (pressures, pump, valve, UV);
pump and tank stats; alerts and latched faults; network and device info.

**FR-UI2.** Any active fault forces the display to the alert page. Buzzer configurable, default
off.

**FR-UI3. Physical fault clear.** A dedicated, confirm-guarded button action clears latched safety
faults. This is the only path — required by FR-UV6.

**FR-UI4. Panel shutdown and enable.** The water system can be shut down and re-enabled entirely
from the panel, with the network down. Confirm-guarded.

---

## 10. Configuration, calibration, commissioning

**FR-C1.** All thresholds, intervals, and calibration constants in NVS with compile-time defaults;
settable over MQTT and viewable on the display.

**FR-C2.** Config schema versioned, with defined migration or reset-with-warning on mismatch.

**FR-C3. Pressure calibration.** Two-point offset and span per channel against a reference gauge.
Two points suffice — unlike the Mimo2+, which needed six-point interpolation because its SAR ADC
was substantially nonlinear. The delta-sigma and industrial analog front ends specified here are
linear to well within sensor error. Structure the calibration table to support multi-point anyway,
in case bench measurement disagrees.

**FR-C4. Baseline capture.** A guided commissioning sequence recording: clean-filter `K` and the
exponent `n` by stepping flow rates; nominal pump running current and start-transient profile;
baseline tank drawdown; baseline away-state pressure decay.

**FR-C5.** Firmware update via USB for v1. OTA is available as an option (D11) and may be enabled
later given the device is indoors and networked.

---

## 11. Development and diagnostics

**FR-DX1.** Simulation mode injecting synthetic pressure and pump signals so control logic and
fault latching can be exercised without water.
**FR-DX2.** Raw diagnostic output — Modbus register values, computed volts, ratiometric ratio —
over serial and a gated MQTT topic.
**FR-DX3.** High-rate capture to SD on command, bounded window (default 5 min), for offline
analysis of pump cycles, start transients, and water hammer.
**FR-DX4.** Host-side unit tests via PlatformIO native for the pure-logic modules — interlock
state machine, cycle analytics, diagnostic rules. These are the parts most worth testing and the
easiest to test without hardware.
**FR-DX5.** Structured logging with runtime-adjustable verbosity.

---

## 12. Phasing

Restructured from v0.1 so that parity arrives first and analytics follow the data, rather than
gating hardware replacement on a six-month fouling curve.

### Phase 0 — Setup
PRD agreed. Hardware selected and ordered. RS485 module update rate verified (RISK-1). Repo
scaffolded on GitHub with VS Code and Claude Code.

### Phase 1 — Parity cutover
Delivers what exists today, on new hardware:
- Viqua AC power control
- Valve control with the reversed-order series interlock
- 12 V valve sense and valve circuit fault
- Independent Viqua NC sense and the latched UV fault (§5.4) — new, and the reason Phase 1 is
  already better than today
- Pump on/off from current threshold
- Both pressures in HA at rate
- Low-pressure cutoff warning
- Local panel display, shutdown/enable, physical fault clear
- MQTT and HA Discovery

**Exit:** Zen17, Z-Wave switch, and Mimo2+ removed. Indigo scripts for this subsystem disabled but
retained.

### Phase 2 — New sensing, observation only
- Droplet installed and integrated into HA
- Pump current transducer and start-transient capture
- Mains sense and ride-through timing
- Unmetered-draw state and hydrant toggle
- Analytics running in **log-only mode** — computed and trended, no alerting

**Exit:** at least one full filter cycle (~6 months) of paired flow and ΔP data, a range of
household draws, and several pump start profiles.

### Phase 3 — Analytics enabled
- Filter fouling model with thresholds tuned to accumulated data
- Tank drawdown trending
- Leak detection alerting enabled
- Control box degradation alerting
- Optional: energy meter (§6.4 Option B), UPS telemetry via NUT, OTA

### Phase 4 — Indigo reduction
Retire remaining Indigo logic for this subsystem. Home/away remains Indigo-mastered until the
broader platform transition proceeds on its own schedule.

**FR-MG1.** A documented rollback exists: original wiring (Zen17, Z-Wave switch, Viqua contact in
series) restorable with hand tools and no firmware. Written down before Phase 1 cutover.

---

## 13. Proposed bill of materials

Prices are indicative only. Items marked **verify** have open selection criteria.

### 13.1 Controller and I/O

| Item | Purpose | Notes |
|---|---|---|
| M5Stack StamPLC (Stamp-S3A) | Main controller | 8 DI, 4 relays, RS485, display, DIN, 6–36 V |
| DIN Modbus RTU analog input module, ≥4 ch | P1, P2, rail ref, pump current | **verify update rate ≥10 Hz aggregate.** Candidates: Widgetlords 8-ch RS485 Modbus AI; LucidControl Lucid485 AI 4/8-ch; Elastel EIO-8AI; Novus DigiRail-2A (2-ch, 10 Hz) |
| DIN terminal blocks, assorted | All field terminations | Sized per §6.5 |
| DIN rail + enclosure | Panel | Adjacent to existing Viqua/valve wiring |
| RS485 termination resistors | Bus integrity | 120 Ω at physical ends |

### 13.2 Pump monitoring

| Item | Purpose | Notes |
|---|---|---|
| Split-core CT, 20–30 A | Pump current pickup | One hot leg of the 240 V feed |
| DIN RMS current transducer, 4–20 mA or 0–10 V out | CT conditioning | **verify response time** — must resolve a ~300 ms start envelope. Candidates: Veris H921, NK Technologies AT series, Dwyer |
| *(Deferred)* Eastron SDM120CTM or SDM630MCT-ETL | Energy, power factor, kWh | Option B, §6.4. SDM630MCT-ETL is ETL listed and handles 1p3w |
| *(Deferred alt.)* IAMMETER WEM3080T | US split-phase energy meter | Modbus RTU plus its own HA integration |

### 13.3 Flow

| Item | Purpose | Notes |
|---|---|---|
| Droplet (Hydrific / LIXIL) | Whole-house flow and volume | Clamps to the 13" vertical 3/4" PEX span. Local push to HA, no plumbing, no restriction |

### 13.4 Power and sensing

| Item | Purpose | Notes |
|---|---|---|
| 12 V DC supply | Valve, controller, mains-sense | **verify** existing supply's headroom vs. valve inrush + controller + analog module |
| 24 V DC supply | Analog module, if required | Depends on module selection |
| Small 12 V DC adapter | Mains-present sense on DI 3 | Must be on a **non-UPS** outlet of the generator-backed circuit |
| microSD card | Event log, high-rate capture | Industrial-grade preferred |

### 13.5 Retained from existing system

Honeywell MIPAN2XX100PSAAX ×2; dedicated 5 V transducer supply; U.S. Solid MSV00039 valve; Viqua
D4+; Liebert PST5 UPS; Square D 9013FSG2M4; Amtrol WX-202.

### 13.6 Removed

Zooz Zen17 and Z-Wave switch (repurposed elsewhere); Mimo2+ ADC role; pump current switch (retained
on DI 4 through commissioning, then freed).

---

## 14. Open decisions

| # | Decision | Status |
|---|---|---|
| D1 | Project name | **Closed** — AquaLink; WellLink reserved |
| D2 | Platform | **Closed** — StamPLC |
| D3 | Firmware approach | **Closed** — custom C++ / MQTT |
| D4 | Viqua contact sensing | **Closed** — NC to DI 2, reversed wiring order per FR-UV2 |
| D5 | Filter exponent `n` | **Closed** — measured once at commissioning, then fixed; only `K` tracked |
| D6 | Automatic protective action | **Closed** — alert-only, except UPS shed and the latched UV/valve faults |
| D7 | Pump sensing | **Closed** — CT + RMS transducer for v1; energy meter deferred |
| D8 | UPS telemetry | **Closed for v1** — passive ride-through timing; NUT on added hardware deferred |
| D9 | Zen17 / Z-Wave switch | **Closed** — removed and repurposed |
| D10 | Flow measurement | **Closed** — Droplet, clamp-on, HA-side |
| D11 | OTA | Open — supported optionally, USB acceptable |
| D12 | Data retention | **Proposed** — SD holds event log plus on-demand high-rate captures; HA recorder for entity history; external time-series store only if trending demands it |
| D13 | Where the filter fit runs in HA | **Proposed** — scheduled pyscript job over logged pairs |
| D14 | Analog module selection | **Open** — gated on RISK-1 update-rate verification |
| D15 | Current transducer selection | **Open** — gated on response-time verification |

---

## 15. Risks

| # | Risk | Mitigation |
|---|---|---|
| RISK-1 | Modbus analog module cannot sustain ≥10 Hz across 4 channels | Verify on bench before Phase 1; ADS1115 fallback for pressure |
| RISK-2 | Current transducer too slow for start-transient capture | Verify response time; fallback to native ESP32 ADC via GPIO.EXT |
| RISK-3 | Latched UV fault causes water outage during unattended periods | Accepted deliberately (§5.4); mitigate with prompt notification |
| RISK-4 | Droplet local API changes or product discontinued | Analytics-only exposure; inline meter remains a fallback |
| RISK-5 | Droplet accuracy on 3/4" PEX below expectation | Field-calibrate; validate against measured container fills |
| RISK-6 | Filter model constants wrong for first ~6 months | Phase 2 runs analytics in log-only mode; no alerting until tuned |

---

## 16. Third-party components and licenses

To be completed as dependencies are fixed.

| Component | Purpose | License |
|---|---|---|
| M5StamPLC | Board support | TBD — confirm |
| M5Unified | Display, buttons | MIT — confirm |
| ModbusMaster or eModbus | RS485 master | TBD |
| PubSubClient or AsyncMqttClient | MQTT | MIT — confirm |
| ArduinoJson | Payloads | MIT |
| ESP-IDF / Arduino-ESP32 | Framework | Apache 2.0 / LGPL |

---

## 17. Open questions for v0.3

1. Confirm the analog module's aggregate update rate from a datasheet (RISK-1, D14).
2. Confirm current transducer response time (RISK-2, D15).
3. Verify the existing 12 V supply's current rating against total connected load.
4. Confirm Viqua NC contact behavior against manual 520351-R RevD §4.6 — specifically whether NC
   is closed in the not-ready state as assumed by FR-UV2.
5. Confirm Droplet's straight-run requirement and PEX rating in writing from Hydrific.
6. Determine whether the Viqua D4+ exposes anything beyond the dry contact worth reading.
7. Establish baseline drawdown for the WX-202 at 40/60 empirically and compare against Amtrol's
   published figure.

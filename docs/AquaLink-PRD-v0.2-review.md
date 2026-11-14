# AquaLink PRD v0.2 — Review for v0.3

**Date:** 2026-11-14
**Reviews:** [`AquaLink-PRD-v0.2.md`](./AquaLink-PRD-v0.2.md)
**Inputs:** LoRa-RAN repo (GateLink StamPLC firmware and bench findings), mc-home-assistant
repo (production HA config), Waveshare and M5Stack product documentation.

This is a list of changes for v0.3, not a revision. Section numbers refer to v0.2. **Applied in [`AquaLink-PRD-v0.3.md`](./AquaLink-PRD-v0.3.md) on 2026-11-14.**

---

## 1. Waveshare Modbus RTU Analog Input 8CH — suitability

**Verdict: suitable for pressure and the 5 V rail reference. Marginal for pump
start-transient capture. Buy the (B) variant.**

### 1.1 What the module is

| Spec | Value | Against §6.2 criteria |
|---|---|---|
| Channels | 8, single-ended or differential | 4 needed; 4 spare |
| ADC | 12-bit. Waveshare's conversion formula (`code × 3300/4095 / op-amp ratio`) shows it's the module MCU's own SAR ADC, referenced to 3.3 V | — |
| Accuracy | ≤ 3‰ (0.3 %) | Matches the v0.2 assumption |
| Update rate | **25 Hz** (Waveshare product page). Doesn't say whether that's per channel or across all channels | **Criterion 1: passes at 10 Hz for pressure. Not proven at 20 Hz for current** |
| Ranges | Set per channel in registers `4x1000–1007`, plus an internal voltage/current jumper per channel | **Criterion 2: only partly met (see 1.2)** |
| Isolation | RS485 power and signal isolated. No kV rating. Analog channels share a ground | Criterion 3: acceptable |
| Mounting | 35 mm DIN, screw terminals, stackable case | Criterion 4: passes |
| Register map | Documented: `3x0000–0007` data (FC04), `4x2000` baud/parity, `4x4000` address | Criterion 4: passes |
| Supply | 7–36 VDC, about 0.4 W | Criterion 5: **runs from 12 V, so no 24 V supply is needed** |
| Baud | 4800–256000. Default 9600 8N1 | Must be set to 115200 at commissioning |
| Price | About $25 | Buy a spare |

### 1.2 The variant choice matters: buy (B)

v0.2 §6.2 assumes 0–5 V and 0–10 V ranges can be mixed across channels. **They can't.** The
voltage ranges are fixed by the hardware variant:

| | Standard (A) | **(B)** |
|---|---|---|
| Voltage modes | 0–5 V, 1–5 V | **0–10 V, 2–10 V** |
| Current modes | 0–20 mA, 4–20 mA (249 Ω shunt) | 0–20 mA, 4–20 mA (499 Ω shunt) |
| Effective voltage full scale | 3.3 V ÷ (32.4/49.9) ≈ **5.08 V** | 3.3 V ÷ (10/32.4) ≈ **10.7 V** |
| Pressure resolution (100 psi over 4 V) | 1.22 mV ≈ 0.031 psi | 2.44 mV ≈ 0.061 psi |
| 0.3 % FS error | ≈ 0.38 psi | ≈ 0.75 psi |
| Reads the 5 V rail (AI3) | **No.** It clips at about 5.08 V, and the firmware may clamp at 5000 mV | Yes |

With (B), all four channels work without a divider. P1, P2 and the rail use 0–10 V, and AI4
uses the current mode if the CT transducer has a 4–20 mA output. The halved resolution stays
far below the transducers' ±1–2 psi error. Two-point calibration (FR-C3) and the ΔP auto-zero
(FR-P7) remove most of the 0.3 % gain and offset error.

**Check the SKU when ordering.** Waveshare's page lists 25767 as (B) and 25821 as the
standard version, but retailers don't always agree.

### 1.3 Ratiometric measurement helps more than v0.2 credits

The ADC reference is the module MCU's 3.3 V rail, not a precision reference. P1, P2 and the
5 V rail all go through the same ADC, so `Vout/Vsupply` (FR-P2) cancels reference drift as
well as transducer-supply drift. Keep FR-P2 as written and add this reason to §6.2.

**Wire the inputs differential**, with AIN− to the transducer return at the 5 V supply's
common. Ground offset in the sensor run then drops out.

### 1.4 Open points for the bench (RISK-1, revised)

1. **What 25 Hz means.** Poll at 100 Hz with a slow ramp on one channel and a fixed level on
   the others, and count how often values change. This shows whether all 8 channels refresh
   together at 25 Hz or take turns.
2. **No data-ready flag and no sequence counter.** If the poll rate runs faster than the
   refresh, the same sample comes back twice. Poll at the module's refresh rate (25 Hz,
   not 20 Hz) or at an integer fraction of it, and timestamp the sample when it changes.
3. Noise floor at a fixed input, and the input impedance (not published) loading the MIPAN
   outputs.
4. Parity codes: the wiki's two tables disagree on even and odd. Use no parity.
5. Bus budget at 115200: one FC04 read of 8 registers is about 29 bytes, or roughly 2.5 ms
   plus turnaround. At 25 Hz that uses about 10 % of the bus, with room for an energy meter.

### 1.5 The limit on pump transients

At 25 Hz there's one sample every 40 ms, which puts about 7 samples across a 300 ms start
envelope. That's enough to see a start that stretches to twice its normal length (FR-WP4).
It won't resolve the shape of the surge. Two things decide whether this is good enough:

- **The CT transducer's response time.** Many DIN RMS transducers respond in 100–600 ms, so
  they would smear the surge regardless of the ADC. This is the bigger risk (RISK-2).
- **Whether GPIO.EXT is still free.** It's the fallback path to the native ADC, and the
  StamPLC AC module may occupy the same bus header (see §3.4 below).

---

## 2. Changes from facts that have moved on

### 2.1 Droplet is installed, on MQTT (§4.1, §4.2, §5.2, §8.1, §12, §13.3)

- In HA, Droplet appears under the **`mqtt` integration**, as `sensor.droplet_flow_rate` and
  `sensor.droplet_volume`, plus Droplet's own `high_flow_alert` and `unusual_flow_alert`.
  FR-FL1 calls it a "local-push integration", which is wrong.
- **FR-FL2 and `sub/flow` in §8.1:** because Droplet publishes to the same Mosquitto broker,
  the firmware can subscribe to Droplet's own topic directly instead of waiting for HA to
  republish it. HA drops out of that path. Pairing still has no protective role.
- **Droplet's MQTT interface**, read from HA's MQTT debug info on 2026-11-14:

  | Topic | Payload | Cadence | Retained |
  |---|---|---|---|
  | `droplet-49B0/state` | `{"server","signal","volume","flow"}` | **About 5 s while water flows, 30 s when idle** | No |
  | `droplet-49B0/leak` | `{"high_leak","low_leak"}` as `ON`/`OFF` | About 60 s | No |
  | `droplet-49B0/health` | `online` | About 1 s | No |
  | `homeassistant/device/droplet-49B0/config` | Device discovery | — | — |

  `flow` is in L/min and is an instantaneous point sample. `volume` is the mL delivered since
  the previous message. HA converts both to gallons.
- **What that means for v0.3:**
  - **Get flow from `volume` ÷ the message interval, not from `flow`.** One sample read
    `flow` 4.91 L/min, and the next read 0.00 while `volume` showed 958 mL delivered across
    those 15 s. For filter-curve pairing (FR-HA6), average ΔP over the same interval.
  - **The volume has a noise floor at zero flow.** Idle messages carry ±5–45 mL per 30 s,
    some of them negative. The HA meters use `net_consumption: true`, so the noise mostly
    cancels. But FR-FL2's "no flow" gate, FR-D1 `unmetered_draw` and FR-HA10 micro-leak
    detection all need a deadband, set from a night of idle data.
  - **Flow resolves to 5 s at best.** That's fine for analytics. FR-D1 should use a
    debounce of 10 s or more, so the gap between Droplet messages doesn't flap
    `unmetered_draw`.
  - **Nothing is retained,** so after a reconnect the firmware treats flow as unknown until
    the next message arrives (up to 30 s). `health` gives a 1 s liveness signal.
- **FR-HA5 is partly built** in `mc-home-assistant/config/packages/mc_droplet_package.yaml`,
  which has hourly and daily meters, a lifetime accumulator and flow statistics. Still to
  add: gallons since filter change and since lamp change.
- **FR-HA10 overlaps** Droplet's built-in high-flow and unusual-flow alerts. Decide whether
  to use them, supplement them, or replace them.
- **§12:** move "Droplet installed and integrated into HA" from Phase 2 to done.
- **RISK-4 and RISK-5:** narrow them now that the sensor runs in place. Field-calibration
  against container fills can start now.

### 2.2 The HA production server exists (§4.1, §8.3, D13)

- Name the server in §4.1: mc-home-assistant, with the Mosquitto core add-on (7.1.1).
- **D13:** put the AquaLink HA side in `mc-home-assistant` as a package
  (`packages/mc_aqualink_package.yaml`), following the Droplet package. The pyscript job
  goes in that repo too.
- **FR-HA1:** an `Indigo-to-HA-migration` repo now exists. If home/away is moving to HA,
  reword FR-HA1 and drop the Indigo bridge from §4.1.

### 2.3 The StamPLC firmware baseline is GateLink (§4.5, §7, §16)

GateLink (`LoRa-RAN/firmware/gatelink`) has a working StamPLC board layer, `board_stamplc.*`.
It covers relays and inputs over the AW9523B, the buttons, buzzer, INA226, LM75, RTC, LCD,
and the microSD behind a SPI lock. It also has a pinned toolchain, an `io_task` that owns
the I²C bus, and a host-test seam. LRAN System PRD §3.5 says AquaLink isn't part of the LRAN
fleet, so reuse means copying the code (MIT), not taking a dependency.

For v0.3:

- **§4.5:** name the GateLink board layer as the starting point, and pin the toolchain
  GateLink proved: `espressif32@6.13.0`, `M5StamPLC@1.2.0`, `M5Unified@0.2.20`,
  `M5GFX@0.2.27`, `ARDUINO_USB_CDC_ON_BOOT=1` (the StamPLC has no USB-UART).
- **§4.4:** the SoC is an **ESP32-S3FN8 with 8 MB flash and no PSRAM**. High-rate capture
  buffers (FR-WP3, FR-DX3) must fit in internal SRAM, or stream to SD.
- **§7.1:** align with GateLink's file layout and its rule that `io_task` alone touches I²C.

### 2.4 GateLink bench findings that change AquaLink requirements

1. **A CPU reset doesn't reset the AW9523B relay latch** (GateLink R-3.5j). After a watchdog
   or panic reset, Relay 2 stays energized until firmware writes the latch. FR-A4 promises
   "reboots to safe defaults — valve closed", and that isn't automatic. **Add a requirement:
   write the relay latch off before anything else at boot.** The AC module's PI4IOE5V6408
   (§3) probably behaves the same way.
2. **The INA226 doesn't measure controller current.** Its bus voltage reads VIN, and its
   shunt sits on the host's 5 V output (GateLink measurement M12). FR-PW7 should say "supply
   voltage" only.
3. **12 V into the opto inputs is marginal.** The EL3H4 gets about 1.76 mA of LED current at
   12 V, and a worst-case part can read below the ESP32's logic-high threshold. All three
   live AquaLink inputs are driven at 12 V: DI 1 (valve 12 V), DI 2 (Viqua NC, fed from the
   12 V COM) and DI 3 (the mains-sense adapter). DI 2 matters most. If it misreads low, the
   firmware sees "UV ready" when it isn't. The hardware interlock still protects the house,
   but FR-UV6 fault detection would fail. **Add a commissioning step: run a dropout-voltage
   test on each input used. If dropout is above about 6 V, add buffering
   (StamPLC-input-conditioning.md).**
4. **Every input shares EXCON_COM.** All channels must be wired the same way, all sinking or
   all sourcing. State this in §6.1.

### 2.5 The StamPLC AC module (new section in §6)

The StamPLC AC (A160) takes 100–240 VAC into an isolated converter with a 12 V, 1 A (12 W)
output that powers the StamPLC. It also has one normally-open relay rated 10 A at 240 VAC,
driven by a PI4IOE5V6408 expander at I²C address 0x44.

| Change | Where |
|---|---|
| Viqua AC power moves to the AC module's relay, keeping mains off the StamPLC's own relay terminals. Onboard Relay 1 becomes a spare | §4.1, §6.1, FR-UV1 |
| Plug the AC module into the **UPS**, so AquaLink rides through outages as §6.5 requires | §6.5 |
| **DI 3 still needs its own adapter on a non-UPS outlet.** The AC module's input is the UPS output, so it can't see utility loss | FR-PW1 |
| **Power budget: 12 W total.** Valve about 5 W plus inrush, StamPLC, Waveshare about 0.4 W, opto wetting current, and CT transducer loop power. Verify against measured valve inrush | §6.5, §13.4, Q3 |
| M5Stack warning: don't connect any power source other than 12 VDC on the StamPLC side. The existing 12 V supply can't be paralleled onto VIN | §6.5 |
| The module uses the StamPLC-Bus header. Check stack compatibility with any GPIO.EXT use (the §6.4 ADC fallback) | §6.4, RISK-2 |
| Remove the 24 V supply from the BOM (the Waveshare runs on 7–36 V) | §13.4 |
| The relay latch may survive a CPU reset (see 2.4, item 1) | §7.3 |

### 2.6 WellLink is now an LRAN node (§1.1)

LRAN defines WellLink as node `0x02`, for well-level monitoring about 100 m from the house.
Update §1.1. Well level published in HA would strengthen FR-WP8 (dry run), FR-P9 and drawdown
analysis, so list it under §3.3.

---

## 3. Corrections inside v0.2

| # | Where | Issue |
|---|---|---|
| C1 | §2.2, §5.6, FR-D1, FR-D4 | **Pump type is inconsistent.** §2.2 says 3-wire submersible with a control box. FR-D1 and FR-D4 mention a **foot valve**, which belongs to a jet pump. The HA Droplet package calls the source "a shallow well". The start-capacitor premise of §5.6 holds only for a 3-wire submersible (Q1) |
| C2 | R-LEGACY-3, FR-V7 | "Relay commanded closed" is ambiguous, because a closed relay means an open valve. Say "Relay 2 energized (valve open commanded)" |
| C3 | §6.2 | Mixing 0–5 V and 0–10 V ranges isn't possible on the Waveshare (see 1.2). AI4's "0–10 V" option isn't available on variant (A) |
| C4 | FR-C3 | Refers to "delta-sigma" front ends. The Waveshare uses a SAR ADC, so confirm two-point linearity on the bench |
| C5 | FR-WP1 | 20 Hz doesn't divide the module's 25 Hz refresh, so samples repeat. Use 25 Hz or 12.5 Hz |
| C6 | FR-P1, RISK-1 | Partly retired: 25 Hz is published. What's left is per-channel behavior and staleness (see 1.4) |
| C7 | §8.1 | `sub/flow` becomes Droplet's native topic, if Q6 is agreed |
| C8 | FR-HA3, FR-HA4 | The guided shutdown prompts for the pump breaker. If WellLink ever gains control of the pump, revisit this. Not needed for v1 |

---

## 4. Pump current sensing (D15, still open)

Three ways to get the CT signal into the StamPLC:

| Option | Path | Transient fidelity | Solder-free | Notes |
|---|---|---|---|---|
| **A. CT transducer with 4–20 mA output → Waveshare AI4** | Split-core CT with its own RMS or average converter (NK Technologies AT/ATR, CR Magnetics, Veris H92x) | Poor to fair. Transducer lag of 100–600 ms plus 40 ms samples | Yes | Simplest. Enough for on/off, running current, dry run, overload and short cycling. Needs a transducer rated at 250 ms or faster to keep FR-WP3 meaningful |
| **B. Raw CT (e.g. 30 A/1 V burdened) → native ESP32 ADC** | Bias network and anti-alias filter into an ADC pin on GPIO.EXT, sampled at 2 kHz or more, RMS per half cycle in firmware | **Best: 8.3 ms per point** | No, needs a small conditioning board | Depends on GPIO.EXT being free alongside the AC module. The ESP32 ADC's nonlinearity is acceptable here (§6.4) |
| **C. Both** | A for the always-on signal, B added later for transients | — | Phase 2 is solder-free | Lowest risk to Phase 1 |

**Recommendation: C.** Specify Option A now, with a transducer whose response time is
250 ms or faster. Keep a Waveshare channel and GPIO.EXT reserved for Option B.

---

## 5. Questions

### 5.1 Answered 2026-11-14

1. **Pump: 3-wire submersible.** §5.6 stands. C1 becomes a wording fix: "foot valve"
   becomes "check valve" in FR-D1 and FR-D4.
2. **CT path: both, phased.** Phase 2 fits a 4–20 mA CT transducer with ≤250 ms response
   into Waveshare AI4. GPIO.EXT and one Waveshare channel stay reserved for a raw-CT fast
   path to the native ADC.
3. **12 V: separate valve supply.** The AC module powers the StamPLC and the Waveshare. The
   existing 12 V supply feeds the valve through the Viqua COM and never connects to VIN.
   The 12 W budget then covers only the controller side. **A consequence to write into
   §6.1:** DI 1 and DI 2 are driven by the valve supply, and DI 3 by the mains-sense
   adapter. Because the inputs share EXCON_COM, sourcing wiring needs those supplies' 0 V
   tied together at COM. Otherwise, use sinking wiring with one wetting supply.
4. **Code reuse: copy GateLink's board layer into this repo** and let it diverge.

5. **Home/away moves to HA, and Indigo will be retired.** FR-HA1 becomes "HA is the master
   of home/away". Drop the Indigo bridge from §4.1 and Phase 4, and remove G7's "reduce
   dependency" framing: the subsystem has no Indigo dependency at all.
6. **Droplet topic:** `droplet-49B0/state`, read directly from HA (see 2.1). The firmware
   subscribes to it, and `sub/flow` leaves §8.1.
7. **The Viqua relay is fail-safe.** It stays unenergized when the Viqua is unpowered, while
   the lamp warms up, and on low UV or any other fault. So NC is closed in every not-ready
   state, as FR-UV2 assumes, and v0.2 Q4 is closed. A broken wire on the NC leg reads as
   "ready", so v0.3 should keep the series interlock as the real protection and treat DI 2
   as monitoring only (see 2.4, item 3).

### 5.2 Open for v0.3

8. Measured valve inrush (now only to size the separate valve supply).

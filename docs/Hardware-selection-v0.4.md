# AquaLink: final hardware selection

**Date:** 2026-12-04
**Builds on:** [PRD v0.3](./archive/AquaLink-PRD-v0.3.md), [Arduino Opta evaluation](./Arduino-Opta-Lite-evaluation.md)
**Folded into:** [PRD v0.4](./AquaLink-PRD.md) as D2 (reconfirmed) and D21–D24

## Decisions

| # | Topic | Decision |
|---|---|---|
| H1 | Platform | **Keep the StamPLC + StamPLC AC.** The Opta RS485 stays the named fallback, still gated on RISK-7, RISK-8 and RISK-9 |
| H2 | Valve power | **Power it from the AC module's 12 V**, on its own fused branch. Retire the separate 12 V valve supply |
| H3 | Transducer power | **Power P1 and P2 from the StamPLC's 5 V**, taken from a Grove port and filtered, with a 12 V → 5 V linear regulator as the fallback. Retire the dedicated 5 V supply |
| H4 | Analog front end | **Waveshare 8CH (B), unchanged.** Stay on the 0–10 V range for the MIPANs. Resolution isn't the limiting factor |
| H5 | Pump current | **Dwyer CCT40-203 (0–10 V, self-powered)** on AI4, set to the 20 A range. Don't buy the 4–20 mA version |

The only separate supply left is the small mains-sense adapter on DI 3. It has to stay on a
non-UPS outlet (FR-PW1).

## H1. StamPLC vs Opta

The Opta evaluation found the two at rough parity. Powering everything from the controller
tips the decision further toward the StamPLC:

- **The AC module is the power plan.** It provides isolated 12 V from mains on the UPS, and
  the StamPLC regulates that down to 5 V. The Opta has no internal supply and no exposed 5 V,
  so it would need a DIN supply plus a separate 5 V source.
- The display, the GateLink board layer and the microSD carry over, as before.

The decision rule hasn't changed: if the StamPLC fails the input dropout test (RISK-7),
relay hold through reset (RISK-8) or the GPIO.EXT check (RISK-9) on the bench, switch to
the Opta RS485.

## H2. 12 V power budget

The AC module supplies 12 V at 1 A, which is 12 W.

| Load | Estimate | Basis |
|---|---|---|
| StamPLC, working | 0.6 W | M5Stack: 47.8 mA at 12 V |
| Wi-Fi TX peaks and backlight | +1.0 W | Allowance; ESP32-S3 TX bursts |
| StamPLC relay 2 coil (valve), normally on | 0.4 W | Typical 5 V relay coil, about 70 mA |
| AC module relay coil (Viqua), normally on | 0.4 W | HF3FF standard coil, 360 mW |
| Waveshare 8CH (B) | 0.4 W | Datasheet |
| P1 + P2 through the onboard 5 V | 0.1 W | About 5 mA each, with conversion loss |
| DI wetting current, 3 live inputs | 0.1 W | About 2 mA each at 12 V |
| CCT40-203 | 0 W | Self-powered from the measured conductor |
| Valve | 5.0 W | Confirmed; about 0.42 A |
| **Total, steady worst case** | **≈ 8 W** | **About 67 % of 12 W** |

- **About 4 W of headroom remains.** The valve's inrush and travel current aren't in the
  table. **Measure them (PRD Q4)**, because a large surge on the shared rail can brown out
  the ESP32.
- **Keep headroom for FR-DI2.** If the input dropout test fails, a 12→24 V wetting boost
  for the inputs adds well under 1 W.

### Wiring the shared 12 V

- **Tap point.** M5Stack wires the PWR-485 power pins straight to the main input, so 12 V
  is available there. Feed a DIN distribution block from it. The Waveshare takes power from
  the same PWR-485 port.
- **Fuse the valve branch** at about 0.75 A, slow-blow, before Viqua COM. Set the final
  value from the measured inrush. A short
  in the field wiring then blows the branch fuse instead of resetting the controller.
- **Never add a second source.** M5Stack's warning about other supplies on VIN still
  applies, and nothing else connects to the 12 V node.
- **The safety chain is unchanged.** The valve's 12 V still runs Viqua COM → NO → relay 2
  → valve. R-LEGACY-2 still holds: if the controller loses power, the valve loses power
  and closes.
- **FR-DI1 gets simpler.** The valve supply and the controller now share one 0 V, so only
  the mains-sense adapter's 0 V ties in at EXCON_COM.
- **This settles PRD open question 3** (valve-supply loss vs an open NC wire). The valve
  supply can no longer fail while the controller runs, except by a blown branch fuse. Put
  a spare DI downstream of the fuse: it tells a blown fuse apart from an open NC wire.

## H3. 5 V for the transducers from Grove

- **Capacity is ample.** M5Stack's load test shows the Grove port at 4.81 V at 700 mA, and
  the two MIPANs draw about 10 mA together.
- **Rail noise is the real cost.** The Grove ports have their own current-limit switch,
  which protects against a short but doesn't filter. The rail still carries ripple from the
  converter that feeds the ESP32, display and Wi-Fi. FR-P2's ratiometric correction cancels slow drift. It doesn't
  cancel fast ripple, because the Waveshare samples AI1–AI3 one after another rather than
  at the same instant. Fix:
  - Add an RC filter on the transducer feed, such as 10 Ω with 100 µF and 100 nF. At 10 mA
    it drops about 0.1 V, which doesn't matter.
  - **Measure AI3 after the filter**, at the node the transducers actually see.
  - Repeat the RISK-1 noise-floor test (§6.2, step 2) once on Grove 5 V and once on a bench
    12 V → 5 V linear regulator. If Grove 5 V is visibly worse after filtering, use the
    regulator. At 10 mA it dissipates about 70 mW, and it isolates the transducers from the
    board's internal rail.
- **Grounding changes.** PRD §6.5 kept the transducer common on the Waveshare's isolated
  analog side. It now becomes the controller's 0 V, which bridges the Waveshare's isolation.
  With one isolated source (the AC module) and everything at SELV, that's acceptable:
  - Keep the differential wiring, with AIN− running to the transducer return.
  - Check whether the MIPAN case is tied to its ground pin. If it is, the plumbing bonds
    controller 0 V to earth. That's fine as a single point; just don't add a second earth
    path elsewhere.
- **Use a screw-terminal breakout.** A Grove-to-screw-terminal adapter inside the
  enclosure meets the §6.5 screw-terminal rule. Use a port whose signal pins aren't needed.
- FR-P4's rail window of 4.5–5.5 V still applies, and it now also catches a Grove
  overload or short.

## H4. Analog resolution on the 0–10 V range

**The 0–10 V range costs about 1.3 bits, and it doesn't matter.**

| Quantity | Value |
|---|---|
| ADC step | 2.44 mV (12-bit over about 10 V) |
| MIPAN span | 0.5–4.5 V = 4 V = about 1640 counts for 100 psi |
| Resolution | **0.061 psi per count** |
| Quantization noise (1σ) | 0.018 psi |
| Transducer error | ±1–2 psi per sensor |
| Waveshare error | 0.3 % ≈ 0.75 psi, removed by two-point calibration (FR-C3) |
| ΔP publish deadband | 0.5 psi (FR-P8) |

- **One count is 8× finer than the publish deadband** and 16–30× finer than the
  transducer's own error. Rolling means (FR-P5, 250 samples over 10 s at 25 Hz) push the
  usable resolution lower still, provided there's at least a count of noise to dither.
- **What actually limits ΔP** is transducer offset drift, which the FR-P7 auto-zero
  handles, and the Waveshare's noise floor, which RISK-1 step 2 measures. ADC step size
  isn't on the list.
- **The rail reference adds no meaningful error.** One count on the 5 V rail is 0.05 %
  of the ratio, about 0.03 psi at 60 psi.
- **The alternative isn't worth it.** The standard variant's 0–5 V range halves the step,
  but it clips the 5 V rail on AI3. A divider would fix that, but it adds a tolerance and
  drift term to buy resolution nothing uses.

## H5. Pump current: CCT40-203 at 0–10 V vs 4–20 mA

**Choose the 0–10 V CCT40-203.** On a 12 V-only system the 4–20 mA version is the wrong
part, and it costs more.

- **A 4–20 mA loop doesn't fit on 12 V.** The Waveshare's current mode uses a fixed 499 Ω
  shunt, so 20 mA drops 10 V across it. A loop-powered transducer typically needs another
  8–12 V on top, which means a 24 V loop supply. That breaks the single-supply plan. The
  PRD's §6.5 lists "CT transducer loop" on the 12 V domain, a latent error that v0.4 should
  correct.
- **The CCT40-203 is self-powered.** It runs from the measured conductor and draws nothing
  from the 12 V rail.
- **It meets D15's speed limit, barely.** Distributors list 250 ms to 90 %, exactly the
  ≤ 250 ms limit. Phase 2 start trending works as planned; Phase 3 is still the path to
  start shape.

### What 4–20 mA would have given you

| | 0–10 V (CCT40-203) | 4–20 mA |
|---|---|---|
| Supply | None (self-powered) | Loop supply, about 24 V on this shunt |
| Open-wire detection | **No.** 0 V means "pump off" and also "wire broken" | Yes: 0 mA is a fault, 4 mA is pump off |
| Noise immunity on long runs | Fair; fine inside one enclosure | Better |
| Load requirement | **≥ 100 kΩ, 1 MΩ preferred** (Dwyer) | Fixed 499 Ω |
| Cost | Lower | Higher |

There are two gaps to close.

1. **No live zero, because the pump is off most of the time.** Close the gap in firmware
   with a plausibility check: P1 rising from cut-in to cut-out with no current above
   threshold means a CT fault. Mark AI4 invalid and alert. This is the same pattern as
   FR-UV8, and it also prevents a dead CT from triggering FR-P9's "tripped" logic.
2. **Input impedance.** The Waveshare doesn't publish its 0–10 V input impedance, and the
   CCT40 needs at least 100 kΩ. A typical 0–10 V divider is 50–200 kΩ, so this is a
   genuine unknown. Bench test:
   - Run a known current through the CT and read the output with a DMM, open-circuit and
     then landed on AI4.
   - A difference of more than about 1 % means the load is too heavy. Buffer the input with
     a rail-to-rail op-amp follower, powered from 12 V, on a DIN carrier.
   - Add this as step 6 of the §6.2 bench plan.

### Range jumper

| Range | Running current, about 5–8 A | 1 % accuracy | Start surge, 30–40 A |
|---|---|---|---|
| 10 A | Near full scale | ±0.1 A | Clips; too tight for the 1.4× overload limit (FR-WP9) |
| **20 A** | **25–40 % of scale** | **±0.2 A** | Clips, but start *duration* is still measured |
| 50 A | 10–16 % of scale | ±0.5 A (±8 % of running current) | Fits |

Use **20 A**. Dry-run (< 60 %), overload (1.4×) and running-current trending all need
running-current fidelity. With a 250 ms response the peak is smeared anyway, so FR-WP3's
"peak current" isn't a real measurement on the Phase 2 path regardless of range. Record it
as a clipped or relative value.

The CCT40 is average-responding, not true RMS. That's fine for a motor's sinusoidal
current. Dwyer's CCT60/70 series is the true-RMS option if the waveform proves distorted.

## Changes made in PRD v0.4

- §2.2, §6.5, §13.4: the valve and transducers run from the controller supply; retire the
  separate 12 V and 5 V supplies; the valve branch is fused; the power-domain table shrinks
  to controller 12 V/5 V plus mains sense.
- §6.2: AI4 is 0–10 V (no jumper); add bench steps 6 (AI4 loading) and Grove-vs-linear
  noise; the transducer common is now controller 0 V.
- §6.4, FR-WP1, §13.2: CCT40-203, 0–10 V, 20 A range, 250 ms to 90 %.
- New FR: CT plausibility check against pressure rise.
- §6.1: a spare DI on the fused valve branch, which answers open question 3.
- §14: D2 reconfirmed; D21–D24 added; D17 superseded by D21.

## Bench checklist added by this note

1. Valve inrush and travel current on the shared 12 V; watch VIN on the INA226 for dips.
2. Noise on Grove 5 V, filtered, compared with a 12 V → 5 V linear regulator (RISK-1 step 2).
3. CCT40-203 output open-circuit vs landed on AI4.
4. Confirm the PWR-485 power pins are live when powered from the AC module, and that the
   branch fuse trips without resetting the StamPLC.

## Sources

- [Dwyer CCT40-203 product page](https://www.dwyeromega.com/en-us/split-core-current-transformers-for-power-measurement-monitoring-3-ranges/Series-CCT40/p/CCT40-203)
- [Global Test Supply listing: 250 ms to 90 %, self-powered, 1 %](https://www.globaltestsupply.com/product/dwyer-cct40-203-solid-core-current-transformer)
- [Dwyer CCT installation and troubleshooting: output load ≥ 100 kΩ](https://www.energycontrol.com/SPEC/Dwyer/CCT_Install.html)
- [M5Stack StamPLC docs: current draw, Grove load test, PWR-485 tied to main input](https://docs.m5stack.com/en/core/StamPLC)

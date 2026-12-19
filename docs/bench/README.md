# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

## Bench state

Update this section whenever the bench wiring or the image on it changes, so the next
session starts from what's actually on the bench.

**As of 2026-12-18, after BN-06, BN-07 and the power rewiring:**

- **Image (2026-12-19):** `env:stamplc` from `fix-button-refs` at `4711e06` (FW-22 and FW-23
  plus the button fix), running from `ota_1` after an OTA. `f3d9f78` is still in `ota_0`.
  The first OTA that day, `456e1e2`, panicked at its first button poll and rolled back: the
  core dump showed `M5StamPLC.BtnA` null, because the link order constructed M5StamPLC before
  M5. Both relays were off throughout, so neither OTA tests held relays (BN-08). USB
  at `/dev/cu.usbmodem1101`; WiFi at 192.168.2.162, TCP console on port 2323 (password set
  in NVS, same as `secrets.h`). It's on the live HA broker as the real device, with
  HA-01's package and alerts live.
- **Mode:** `manual`, UV off, valve closed, no latches.
- **Power:**
  - Controller: the StamPLC AC module, through its 120 V breaker. 12.22 V on the DC terminal
    (2026-12-11). The box powers down only as a whole, because the AC module can't be unplugged.
  - Waveshare: the 12 V and GND pins of PWR-485, on the proper 3.96 mm connector (D25).
  - MIPAN: Grove port A 5 V. 5.01 V on the 12 V supply alone, 5.17 V with USB connected (BN-06).
  - Valve branch: an external 12 V supply through a 1 A **fast-blow** fuse, its 0 V common with
    the StamPLC's (D31). The 1 A slow-blow fuses are on order.
- **Inputs:** DI 5 (valve branch) on the fused 12 V. DI 2 ("UV not ready") also on the fused
  12 V, directly and temporarily, so it always reads "not ready": the valve can't open, and
  switching UV on latches `uv_fault` at the warm-up timeout. DI 3 on the wiper of a 10 kΩ pot
  across the Grove 5 V (BN-03; top stop 4.56 V, DI 3 on).
- **Viqua stand-in:** none working. K4 did this until DI 2 moved. BN-04 and BN-05 need an SPDT
  toggle: COM on the fused 12 V, NC to DI 2, NO to K1 COM. Take the direct wire off DI 2 when
  it's fitted.
- **Outputs:** nothing on K1's NO (no dummy valve load yet, see BN-04). K1's COM was fed from
  K4's NO; check it before BN-04. Nothing on the AC relay's L out.
- **Waveshare:** on PWR-485, commissioned (FW-10): 115200 8N1, address 1, AI1–AI4 at
  0–10 V, firmware V2.10. AI1: the spare MIPAN, powered from the Grove 5 V (about 460 mV at
  0 psi), on an adjustable regulator with a ball valve. Vent it before disconnecting. AI3: the Grove 5 V (about 4.99 V). AI4: the CCT40-203 on its
  20 A range, around the hot of an outlet circuit in the junction box. One turn through the
  CT, with a clamp meter on it, so keep loads under 20 A.
- **Not fitted:** the second transducer (AI2), an SD card (D29).
- **Bench tool:** `firmware/scripts/mbpoll.py <seconds> <interval> <out.csv>` logs AI1–AI4
  over the TCP console.

**Bring-up tool:** `pio run -e stamplc_bringup -t upload --upload-port <port>`, then a
serial monitor at 115200 and `help`. It switches every relay with no interlock, so flash
`env:stamplc` back when done. It also has BN-02's reset probes (`reset`, `bn02`).

## Template

```markdown
# BN-xx <title>

**Date:**
**Firmware:** commit or build
**Verdict:** pass / fail / decision made

## Setup
Hardware, wiring, instruments, and anything that differs from the schematic.

## Method
Steps as actually run.

## Results
Raw numbers in tables. Attach captures or photos alongside this file.

## Outcome
What this settles in the PRD (requirement, risk, decision, or open question), and any
follow-up task.
```

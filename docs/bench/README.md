# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

## Bench state

Update this section whenever the bench wiring or the image on it changes, so the next
session starts from what's actually on the bench.

**As of 2026-12-18, after BN-06 and BN-07:**

- **Image:** `env:stamplc` from `fw-11-storage` at `f3d9f78`, running from `ota_0` after a
  USB flash. USB
  at `/dev/cu.usbmodem1101`; WiFi at 192.168.2.162, TCP console on port 2323 (password set
  in NVS, same as `secrets.h`). It's on the live HA broker as the real device, with
  HA-01's package and alerts live.
- **Mode:** `manual`, UV off, valve closed, no latches.
- **Power:** 12 V on the DC terminal (12.22 V on 2026-12-11), Grove port A 5 V at the DIN
  junction block: 5.01 V on the 12 V supply alone, 5.17 V with USB connected (BN-06). The AC module is fed through its 120 V breaker. The box powers down only
  as a whole, because the AC module can't be unplugged.
- **Inputs:** DI 5 (valve branch) on fused 12 V. DI 3 on the wiper of a 10 kΩ pot across
  the Grove 5 V (BN-03; top stop 4.56 V, DI 3 on). With DI 3 on, the controller reports
  `levels=0x16`.
- **K4 stands in for the Viqua:** COM on fused 12 V, NC to DI 2 ("not ready" with K4 off),
  NO to K1 COM, so K1 gets power only with K4 on ("ready"). Only the bring-up image can
  switch K4; on `env:stamplc` K4 stays off, so switching UV on latches `uv_fault` at the
  warm-up timeout. BN-05 uses a toggle switch for this.
- **Outputs:** K1's COM fed from K4's NO, nothing on K1's NO (no dummy valve load yet, see
  BN-04), nothing on the AC relay's L out.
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

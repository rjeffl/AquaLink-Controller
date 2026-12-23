# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

## Bench state

Update this section whenever the bench wiring or the image on it changes, so the next
session starts from what's actually on the bench.

**As of 2026-12-23, after FW-30 bench steps 1 to 11 and the yellow padlock:**

- **Image (2026-12-23):** `env:stamplc` from `fw-30-panel-lock` (`7243ed9`), running from
  `ota_0`. `ota_1` has `6b5b3d2`, the same without the yellow padlock. `pressure` is at `observe`; every other feature is `off`. `buzzer` is on, and
  stays on for the install (Jeff, 2026-12-22).
  Reset options: hold UV, and **close** the valve (changed at the panel, 2026-12-20; the default is
  reopen). Spare `relay4` is enabled. P1 and P2 hold the spare MIPAN's calibration, against an
  unverified gauge. USB is unplugged; WiFi at 192.168.2.50 (DHCP; it was .162), TCP console on port 2323 (password set
  in NVS, same as `secrets.h`). It's on the live HA broker as the real device, with
  the FW-30 package and dashboard live.
- **Mode:** `manual`, **water system off and K4 off (not ready)**, valve closed, no latches. `valve_close_unconfirmed` is
  still listed (acknowledged), until the valve next has 60 s of power. **The panel is locked** for FW-30 step 12, so HA can't turn on the system, UV or the valve. Unlock at the panel after 09:00 on
  2026-12-24: Control, Panel lock.
  Turn UV on before K4: ready with UV off latches `uv_sense_fault`. With UV on and ready, turning K4 off
  latches `uv_fault`; turn UV off before clearing it, or it latches again. To shut down, turn the water system off,
  then K4 off within `uv_sense_settle_s` (5 s).
  Last checked 2026-12-23 21:44 UTC. DI 3 (mains) read on 2026-12-22.
- **Power:**
  - Controller: the StamPLC AC module, through its 120 V breaker. 12.22 V on the DC terminal
    (2026-12-11). The box powers down only as a whole, because the AC module can't be unplugged.
  - Waveshare: the 12 V and GND pins of PWR-485, on the proper 3.96 mm connector (D25).
  - MIPAN: Grove port A 5 V. 5.01 V on the 12 V supply alone, 5.17 V with USB connected (BN-06).
  - Valve branch: an external 12 V supply through a 1 A **fast-blow** fuse, its 0 V common with
    the StamPLC's (D31). The 1 A slow-blow fuses are on order.
- **Inputs:** DI 5 (valve branch) on the fused 12 V. DI 2 ("UV not ready") on K4's NC.
  DI 1 (12 V at the valve) on K1 NO. DI 3 on the wiper of a 10 kΩ pot across the Grove 5 V
  (BN-03; top stop 4.56 V, DI 3 on).
- **Viqua stand-in:** K4, switched from HA (`switch.aqualink_spare_relay_4`): COM on the fused 12 V,
  NC to DI 2, NO to K1 COM. It doesn't follow the UV relay. BN-09 step 1 needs the manual SPDT
  switch back in its place.
- **Outputs:** K1 NO to DI 1, with no valve load. Nothing on the AC relay's L out.
- **Waveshare:** on PWR-485, commissioned (FW-10): 115200 8N1, address 1, AI1–AI4 at
  0–10 V, firmware V2.10. AI2, jumpered to AI1: the spare MIPAN, powered from the Grove 5 V (about 460 mV at
  0 psi), on an adjustable regulator with a ball valve. Vent it before disconnecting.
  AI3: the Grove 5 V (about 4.99 V). AI4: the CCT40-203 on its
  20 A range, around the hot of an outlet circuit in the junction box. **Four turns** through the
  CT, with a 100 W bulb on a smart switch as the pump load, so AI4 reads four times the load current.
- **Not fitted:** a second transducer, an SD card (D29).
- **K4 follower:** `firmware/scripts/viqua_follow.py <host> <log file>` turns K4 off about 1 s after UV power goes off, and
  logs `status`. `--run '<command>'` sends console commands. Turn K4 on from HA.
- **Next:** [`FW-30.md`](./FW-30.md) § Next session.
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

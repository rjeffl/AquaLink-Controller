# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

## Bench state

Update this section whenever the bench wiring or the image on it changes, so the next
session starts from what's actually on the bench.

**As of 2026-12-25 22:55 UTC, after the full-image checks ([`FW-17.md`](./FW-17.md)):**

- **Image (2026-12-24):** `env:stamplc` from `main` (`bb1c2e2`), running from `ota_0`. `ota_1` has `8c3a643` (FW-33). Going back
  to it restarts the pump totals from 0. All five features are at `observe`. `pump_on_a` and `pump_off_a` are 2 and 1 A, for the
  bulb. `buzzer` is on, and stays on for the install (Jeff, 2026-12-22).
  Reset options: hold UV, and **close** the valve (changed at the panel, 2026-12-20; the default is
  reopen). Spare `relay4` is enabled. P1 and P2 hold the spare MIPAN's calibration, against an
  unverified gauge. USB is unplugged; WiFi at 192.168.2.50 (DHCP; it was .162), TCP console on port 2323 (password set
  in NVS, same as `secrets.h`). It's on the live HA broker as the real device, with
  the HA-02 and HA-03 package and dashboard live. The lamp record was reset on 2026-12-25. One capture, ID 4, is in flash.
- **Mode:** `manual`, **water system off and K4 off (not ready)**, valve closed, panel
  **unlocked**, no latches. `low_pressure` is up, log-only, because P1 is at 0 psi.
  Turn UV on before K4: ready with UV off latches `uv_sense_fault`. With UV on and ready, turning K4 off
  latches `uv_fault`; turn UV off before clearing it, or it latches again. To shut down, turn the water system off,
  then K4 off within `uv_sense_settle_s` (5 s).
  Last checked 2026-12-25 22:55 UTC.
- **Power:**
  - Controller: the StamPLC AC module, through its 120 V breaker. 12.22 V on the DC terminal
    (2026-12-11). The box powers down only as a whole, because the AC module can't be unplugged.
  - Waveshare: the 12 V and GND pins of PWR-485, on the proper 3.96 mm connector (D25).
  - MIPAN: Grove port A 5 V. 5.01 V on the 12 V supply alone, 5.17 V with USB connected (BN-06).
  - Valve branch: an external 12 V supply through a 1 A **fast-blow** fuse, its 0 V common with
    the StamPLC's (D31). The 1 A slow-blow fuses are on order.
- **Inputs:** DI 5 (valve branch) on the fused 12 V. DI 2 ("UV not ready") on K4's NC.
  DI 1 (12 V at the valve) on K1 NO. DI 3 on the USB mains adapter, which HA switches with
  `switch.shop_al_mains_sim`. Leave it on.
- **Viqua stand-in:** K4, switched from HA (`switch.aqualink_spare_relay_4`): COM on the fused 12 V,
  NC to DI 2, NO to K1 COM. It doesn't follow the UV relay. BN-09 step 1 needs the manual SPDT
  switch back in its place.
- **Outputs:** K1 NO to DI 1, with no valve load. Nothing on the AC relay's L out.
- **Waveshare:** on PWR-485, commissioned (FW-10): 115200 8N1, address 1, AI1–AI4 at
  0–10 V, firmware V2.10. AI2, jumpered to AI1: the spare MIPAN, powered from the Grove 5 V (about 460 mV at
  0 psi), behind a ball valve, and **at 0 psi since 2026-12-25**. The compressor and regulator are detached; attach them to add
  pressure. Vent it before disconnecting.
  AI3: the Grove 5 V (about 4.99 V). AI4: the CCT40-203 on its
  20 A range, around the hot of an outlet circuit in the junction box. **Four turns** through the
  CT, with a 100 W bulb on `switch.shop_al_pump_sim` as the pump load, so AI4 reads four times the load current.
  AI6 to AI8: the temperature input board with its three probes, calibrated 2026-12-25
  ([`Temp-input-board-review.md`](../Temp-input-board-review.md)).
- **Not fitted:** a second transducer, an SD card (D29).
- **K4 follower:** `firmware/scripts/viqua_follow.py <host> <log file>` turns K4 off about 1 s after UV power goes off, and
  logs `status`. `--run '<command>'` sends console commands. Turn K4 on from HA.
- **HA:** `MC Away` off. Mute-everything is on until 2027-01-05 12:00. Its MQTT birth and will messages are retained.
- **Next:** BN-09.
- **Bench tool:** `firmware/scripts/mbpoll.py <seconds> <interval> <out.csv>` logs AI1–AI4
  over the TCP console.
- **Next firmware check:** [`FW-34.md`](./FW-34.md), the MQTT drops. Its step 1 needs the image that's on the unit now.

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

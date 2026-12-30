# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

## Bench state

Update this section whenever the bench wiring or the image on it changes, so the next
session starts from what's actually on the bench.

**As of 2026-12-30 23:03 UTC, after BN-05 ([`BN-05.md`](./BN-05.md)). HA-09's driver is stopped, but its
package is still installed, so K4 still follows UV:**

- **Image:** `env:stamplc`, `3d5dcac` (FW-35, which includes FW-34), a clean build in both slots, running from `ota_1`.
  Since BN-05, `pressure`, `pump`, `mains` and `droplet` are at `observe` and `temperature` is `off`, as DP-02 wants them. `pump_on_a` and `pump_off_a` are 2 and 1 A, for the bulb. `buzzer` is on, and stays on for the
  install (Jeff, 2026-12-22). Reset options are the defaults since BN-09: hold UV, and **reopen** the valve (it was close). Spares `relay2` and `relay4` are
  enabled. P1 and P2 are uncalibrated. USB is unplugged; WiFi at 192.168.2.50
  (DHCP), TCP console on port 2323 (password set in NVS, same as `secrets.h`). It's on the live HA broker as the real device, with
  the HA-02 and HA-03 package and dashboard live. The bench data reset ran on 2026-12-30, so the pump baseline, lamp record and auto-zero
  history are empty; only the temperature board's calibration was put back. One capture, ID 4, is in flash.
- **Mode:** `auto`, **UV on and the valve open**, driven by HA. No latches, panel unlocked.
  To shut down: turn off the water system. K4 follows UV by itself while HA-09's package is
  installed. Turn UV off before switching off the external 12 V supply. Losing that supply while the controller runs latches
  `valve_branch_fault`.
  Without the package, turn UV on before K4: ready with UV off latches `uv_sense_fault`. With UV on and ready, turning K4 off
  latches `uv_fault`; turn UV off before clearing it, or it latches again.
- **Power:**
  - Controller: the StamPLC AC module, through its 120 V breaker. 12.22 V on the DC terminal
    (2026-12-11). The box powers down only as a whole, because the AC module can't be unplugged.
  - Waveshare: the 12 V and GND pins of PWR-485, on the proper 3.96 mm connector (D25).
  - MIPAN: Grove port A 5 V. 5.01 V on the 12 V supply alone, 5.17 V with USB connected (BN-06).
  - Valve branch: an external 12 V supply through a 1 A **slow-blow** fuse (Jeff, reported 2026-12-28; it was
    fast-blow), its 0 V common with the StamPLC's (D31).
- **Inputs:** DI 5 (valve branch) on the fused 12 V. DI 2 ("UV not ready") on K4's NC.
  DI 1 (12 V at the valve) on K1 NO. DI 3 on the USB mains adapter, which HA switches with
  `switch.shop_al_mains_sim`. HA-09 drives it; otherwise leave it on. DI 4 on K2 NO, with K2 COM on the fused 12 V, since
  2026-12-27 (HA-09): it follows the pump load, as the old current switch would.
- **Viqua stand-in:** K4 since BN-09 step 11, switched from HA (`switch.aqualink_spare_relay_4`): COM on the fused 12 V,
  NC to DI 2, NO to K1 COM. HA-09's package makes it follow UV power. The manual switch is out, and K3 and DI 6 to 8 aren't
  wired.
- **Outputs:** K1 NO to DI 1, with no valve load. Nothing on the AC relay's L out.
- **Waveshare:** on PWR-485, commissioned (FW-10): 115200 8N1, address 1, AI1–AI4 at
  0–10 V, firmware V2.10. AI1: the spare MIPAN, powered from the Grove 5 V (about 460 mV at
  0 psi), behind a ball valve. It read 0 psi at 22:55 UTC on 2026-12-25 and **50.5 psi at 23:20**. The compressor and regulator were
  detached at 22:55 UTC. Vent it before disconnecting.
  AI2: the 10 kΩ pot's wiper, across the Grove 5 V and 0 V, near mid-point (2.44 V, 50.4 psi), since 2026-12-27.
  **Since 20:28 UTC on 2026-12-29 the pot's wiper drives both AI1 and AI2** (about 51.2 psi), and the spare MIPAN is off AI1.
  ΔP therefore reads about zero whatever the pot does.
  AI3: the Grove 5 V (about 4.99 V). AI4: the CCT40-203 on its
  20 A range, around the hot of an outlet circuit in the junction box. **Four turns** through the
  CT, with a 100 W bulb on `switch.shop_al_pump_sim` as the pump load, so AI4 reads four times the load current.
  AI6 to AI8: the temperature input board with its three probes, calibrated 2026-12-25
  ([`Temp-input-board-review.md`](../Temp-input-board-review.md)).
- **Not fitted:** a second transducer, an SD card (D29).
- **K4 follower without HA-09's package:** never run both. `firmware/scripts/viqua_follow.py <host> <log file>` turns K4 off about 1 s after UV power goes off, and
  logs `status`. `--run '<command>'` sends console commands. Turn K4 on from HA.
- **HA:** the temporary bench package `mc_aqualink_bench_package.yaml` is live (HA-09); remove it after BN-05. `MC Away` off. Mute-everything is on until 2027-01-05 12:00. Its MQTT birth and will messages are retained.
- **Next:** BN-05 passed on 2026-12-30 ([`BN-05.md`](./BN-05.md)), so this image is the one to install (DP-02). A firmware change would mean a
  new soak. To run HA-09's driver again, set all five features to `on` first.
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

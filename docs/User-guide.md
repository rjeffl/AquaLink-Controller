# AquaLink user guide

How to run the water system from the panel and from Home Assistant (HA). It describes the firmware as
of FW-27 (2026-12-22) in `manual` control mode, with the default times. The times are settings.

## The one rule

**Water flows only when UV is on and the Viqua reports ready.** Nothing on the panel or in HA can
open the valve otherwise. If UV isn't ready, the valve waits or stays closed.

**The panel screens are being replaced** (FW-28), so expect this guide to change.

## Quick reference

| I want to | At the panel | In HA (MC AquaLink dashboard) |
|---|---|---|
| Turn everything off | **B**, then **B** again | Turn **Water system** off. This can wait up to 15 min |
| Turn on after a panel shutdown | **B**, then **B** again | Not possible. What's turned off at the panel is turned on there |
| Turn on after a power cut | **B B** (off), then **B B** (on) | **Water system** on |
| Close only the valve | Not available | **Request water** off |
| Reopen only the valve | Not available. B B, then B B, restarts UV too | **Request water** on |
| Clear a UV or valve fault | **C**, then **C** again | Not possible, by design |
| Acknowledge other alerts | Not available | **Acknowledge alerts** |

## The panel

### Buttons

| Button | What it does |
|---|---|
| **A** | Next page. If the bottom row is asking you to confirm, A cancels instead |
| **B** | Shuts the whole system down, or turns it back on after a panel shutdown |
| **C** | Clears a latched safety fault. On a settings page with no such fault, changes the setting |

**B and C need two presses within 5 seconds.** The first press only asks, and the bottom row shows
the question, such as `B again: shut down`. Press the same button again to do it. Any other button, or
waiting 5 seconds, cancels.

### The bottom row

The bottom row says what the buttons do now:

| It shows | Meaning |
|---|---|
| `A>pg B:off` | A goes to the next page. B would shut the system **down** |
| `A>pg B:on` | The system is shut down from the panel. B would turn it **on** |
| `C:clear` | A safety fault is latched, and C would clear it |
| `C:set` | This page has a setting, and C would change it |

`B:off` is what B will do, not the state now. It also appears when UV and the valve are already off,
for example after a power cut.

### Pages

Press A to step through them. After 60 seconds without a press, the panel goes back to the summary,
or to the alerts page while there's a fault.

| Page | Shows |
|---|---|
| AquaLink (summary) | UV, valve, pump, P1 and P2, control mode, shutdown |
| Pump | Pump, mains, tank pressure and ΔP, lamp hours, days and starts |
| Alerts | Current alerts. `!` is an alarm and `*` a warning. A latched safety fault is in red |
| Network | WiFi, IP address, MQTT, firmware, time since start |
| Reset | What UV and the valve do after a controller restart. **C C** changes it |
| Feature (5 pages) | `off`, `observe` or `on` for each feature. **C C** changes it |
| Spare (6 pages) | Enables spare relays and inputs. **C C** changes it |

On the last three, the `C:` line shows what you'd change to. Leave them alone in normal use.

## Turning the system on

At the panel, with `B:on` on the bottom row: press **B**, then **B** again.

1. **UV may wait.** The lamp must have been off for 5 minutes, and that count restarts when the
   controller powers up. The summary shows `UV off` meanwhile, **with no countdown**. The request was
   taken, so don't press B again: that starts a shutdown.
2. **UV warms up.** The summary shows `UV warming`. If the Viqua isn't ready within 5 minutes, a UV
   fault latches.
3. **The valve opens** by itself once UV is ready: `UV ready`, `Valve open`.

**After a power cut**, UV and the valve stay off until someone turns them on. If the system was on, the
panel shows `B:off`, because it wasn't shut down from the panel. Press B B to shut down, then B B to turn on.

## Turning the system off

- **Panel, B B:** the valve closes and UV turns off at once. HA can't turn it back
  on, even after a power cut or restart.
- **HA, Water system or UV power off:** waits until UV has been on for 15 minutes and the valve open for 60
  seconds. The panel counts down with `UV off in …`. **Close the manual ball valve first if you can:** UV
  goes off, and the valve stays open for up to 10 seconds to test that the Viqua cuts its power. It
  normally takes about a second. **Interlock test** shows the result.
- **HA, Request water off:** closes the valve and leaves UV on. It waits until the valve has been
  open for 60 seconds. The panel counts down with `Valve close in …`.

## Faults and alerts

**Safety faults** (UV fault, UV sense fault, valve circuit fault, valve branch fault, interlock fault) close the valve
and latch.

1. Find and fix the cause first. If it's still there, the fault latches again.
   An **interlock fault** means the Viqua didn't cut the valve's power when UV went off: keep the manual ball
   valve closed until that's repaired.
2. At the panel, press **C**, then **C** again.
3. **The valve stays closed after the clear.** Turn water back on from HA with **Request water**, or
   at the panel with B B, then B B.

**Everything else** (low pressure, sensors, Modbus and so on) doesn't move the valve. These
alerts end when the cause goes away, but an alarm keeps the panel showing `FAULT` until someone presses
**Acknowledge alerts** in HA. The panel returns to the alerts page until then. A still works for looking
at other pages.

## Home Assistant

- **Request water** is the main valve switch. It asks for the valve to open. It's a request, not the valve's position: check
  **Valve state** for that. While a close is waiting, the switch reads off with the valve still open.
- **UV power** works the same way: check **UV state**.
- **If a switch flips back or nothing happens,** look at **Last command** on the dashboard's second tab. Open it
  to see `result` and `reason`:

| Result and reason | Meaning |
|---|---|
| `accepted` | Done |
| `deferred`, `uv_min_off_time` | UV will turn on when it's been off for 5 minutes |
| `deferred`, `uv_warming` | The valve will open when UV is ready |
| `deferred`, `valve_dwell` | The valve will open when it's been closed for 30 seconds |
| `deferred`, `valve_min_open` | Waiting until the valve has been open for 60 seconds |
| `deferred`, `uv_min_on_time` | UV will turn off when it's been on for 15 minutes |
| `deferred`, `interlock_test` | The valve will close when the interlock test ends, within 10 seconds |
| `rejected`, `panel_hold` | Turned off at the panel. Turn it on there |
| `rejected`, `interlock: uv_not_ready` | UV is off. Turn on UV power first, then request water |
| `rejected`, `interlock: uv_fault` (or another fault) | Clear the fault at the panel first |
| `rejected`, `control_mode` | `auto` isn't available in `manual` mode |

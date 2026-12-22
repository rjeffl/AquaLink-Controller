# UI controls review

**Date:** 2026-12-21
**Status:** settled 2026-12-22. The decisions are in [`UI-recommendations.md`](./UI-recommendations.md) §6 and PRD
D37–D40; the work is plan tasks FW-27, FW-28 and HA-10. This brief is kept as the record of the controls
as they were before.
**Covers:** the panel and Home Assistant (HA), as they work in the FW-12 firmware and today's
dashboard

The controls were built from the requirements, and which ones are wanted was never discussed. This
brief lists every control and what it does, then the decisions to make. **Nothing changes in the
firmware or on the dashboard until those decisions are made.**

Write answers in the [decisions](#5-decisions-to-make) section, or mark up the Keep columns.

## 1. How the system behaves

These facts limit what any control can do:

- **Water needs UV.** The valve opens only when UV is on, the Viqua reports ready and no safety fault is
  latched. The Viqua's contact is also wired in series with the valve, so no control can get around it.
- **UV and the valve are separate.** The valve can close with UV left running. Turning UV off always
  closes the valve.
- **Safety faults clear only at the panel.** That's a safety requirement and isn't up for review.
- **Some changes wait:**

| Wait | Default | Applies to |
|---|---|---|
| UV minimum off time | 5 min | Turning UV on. Counted again after a power cut |
| UV warm-up | Up to 5 min | The valve opens when the Viqua reports ready |
| UV minimum on time | 15 min | Turning UV off from HA. The panel shutdown ignores it |
| Valve minimum closed time | 30 s | Opening |
| Valve minimum open time | 60 s | Closing from HA. The panel shutdown ignores it |

- **Control mode is `manual`.** After a power cut, UV and the valve stay off until someone turns them on.
  In `auto`, UV comes back by itself and the valve opens when UV is ready.

## 2. The panel today

Three buttons and a small screen. B and C need a second press within 5 seconds. A, or
waiting, cancels.

| Button | What it does | Keep? |
|---|---|---|
| A | Next page, or cancel | |
| B, B | Shut down UV and the valve at once. After a panel shutdown, turn both back on | |
| C, C | Clear a latched safety fault | Required |
| C, C on a settings page | Change that page's setting, when no safety fault is latched | |

| Page | Shows | Can change | Keep? |
|---|---|---|---|
| AquaLink (summary) | UV, valve, pump, P1, P2, control mode, shutdown | | |
| Pump | Pump, mains, tank pressure, ΔP, lamp hours, days and starts | | |
| Alerts | Current alerts and the newest reason | | |
| Network | WiFi, IP address, MQTT, device ID, firmware, uptime | | |
| Reset | What UV and the valve do after a controller restart | Yes | |
| Feature, 5 pages | Pressure, pump, mains, Droplet, temperature: `off`, `observe` or `on` | Yes | |
| Spare, 6 pages | Relays 2–4 and inputs 6–8: enabled or disabled | Yes | |

That's 16 screens to step through with one button. After 60 seconds without a press, the panel goes back
to the summary, or to Alerts while there's a fault.

**The panel can't:** open or close the valve alone, turn UV on or off alone, or acknowledge alerts that
aren't safety faults.

## 3. Home Assistant today

The MC AquaLink dashboard has four tabs. It's visible to administrators only.

### Overview tab

| Control | What it does | Keep? |
|---|---|---|
| Request water | **The main valve switch.** On asks the valve to open; it opens only if section 1 allows. Off closes it. UV isn't touched | |
| UV power | UV lamp power. Off also closes the valve | |
| MC Away | Tells the controller nobody's home. Doesn't move the valve or UV | |
| Acknowledge info alerts | Dismisses alerts that aren't safety faults. Shown only when health isn't OK | |

"Request water" is only a dashboard label. The PRD doesn't use it.

Also shown: active faults, health, valve, UV, well pump, flow, water used today, and a 24-hour history.

### Status tab

Read-only: alert list, latched faults, valve and UV detail, lamp age, last command, last outage, WiFi and
firmware, history and log.

### Configuration tab

| Control | What it does | Keep? |
|---|---|---|
| MC Away | Same as on Overview | |
| Valve mode | `auto` or `closed`. Hidden in `manual` mode, where `auto` is refused | |
| Well pump long run | Minutes before HA alerts | |
| Controller offline | Minutes before HA alerts | |
| Record lamp replaced | Resets lamp hours, days and starts | |

Control mode and the after-restart settings are shown here but can't be changed.

### Notifications tab

| Control | What it does | Keep? |
|---|---|---|
| 15 alert levels | `Off`, `Low`, `Normal`, `High` or `Critical` for each kind of alert | |
| Mute everything (testing) | Silences all notifications, **safety faults included**. On now, and must be off at cutover | |
| Mute normal and low alerts | Never silences a safety fault | |
| Email high and critical alerts | On or off | |
| Restore default levels | Resets the 15 levels | |

### Not on the dashboard

These are on the AquaLink device page only:

| Control | What it does | Keep? |
|---|---|---|
| 23 numbers | UV and valve times, lamp-age limits, pressure limits and filtering, away time limit | |
| Spare relays 2–4 | On or off, once enabled at the panel or console. Relay 4 is the bench's stand-in for the Viqua contact | |

## 4. Console only

The console is a password-protected text connection on the local network, for setup and service. It can
also do what HA and the panel do, except clear a safety fault or shut down from the panel. Only
the console can set the control mode, calibrate pressure, and change network settings, passwords and
the device ID.

## 5. Decisions to make

| # | Question | Suggestion | Answer |
|---|---|---|---|
| 1 | What turns the house water on and off day to day, in HA? | The valve alone, named "Main water valve", with Open and Close. UV keeps running, because each restart wears the lamp and means a wait | |
| 2 | Where does UV power belong in HA? | In a maintenance area, away from the everyday control | |
| 3 | Should the panel control the valve alone, or only the whole system? | Both: the valve alone for everyday use, and the whole-system shutdown | |
| 4 | `manual` or `auto` control mode once installed? | Not suggested yet. `auto` restores water after a power cut with nobody there; `manual` waits for a person | |
| 5 | Should the panel acknowledge non-safety alerts? | Yes. Otherwise it keeps showing `FAULT` when HA is down | |
| 6 | Which panel pages stay in the normal rotation? | The first four, with the 12 settings screens moved behind a service menu | |
| 7 | Who gets the HA controls? | Not suggested yet. The dashboard is admin-only today | |
| 8 | Which other controls should go, move or be renamed? | Use the Keep columns | |

## 6. Problems found on 2026-12-21

| # | Where | Problem |
|---|---|---|
| 1 | Panel | After a power cut, B only offers "off". Turning on takes B, B to shut down, then B, B to turn on |
| 2 | Panel | While UV waits out its 5 minutes, the screen shows `UV off` with no countdown, as if nothing happened |
| 3 | Panel | With the valve closed and UV running, such as after a fault clear, the only way to reopen is a full shutdown and restart, which takes over 5 minutes |
| 4 | Panel | Low pressure and other non-safety alarms keep the panel returning to Alerts until HA or the console acknowledges them |
| 5 | HA | A refused or waiting command isn't explained on Overview. The switch flips back, or reads off while the valve is still open. The reason is only in Last command, on the Status tab |
| 6 | HA | A spare relay's switch reads `unknown` for a short time after it's enabled |

**What was tested:** the HA valve switch opened and closed the bench's valve output, with the close waiting
out the minimum open time. The HA UV switch wasn't tested. Jeff reported that manual control from HA
didn't seem fully functional; no valve or UV command from HA other than the test's is in the log since
2026-12-19, so **which control was used, and what it did, is still to be found out.**

## 7. Changes proposed, not agreed

1. B offers "on" whenever the system is off.
2. The panel counts down to UV turning on.
3. The panel can reopen the valve without restarting UV.
4. HA's Overview shows a plain status line, such as "Valve closes in 40 s" or "Refused: UV is off".

None of them bypass the interlock or change how safety faults are cleared.

## 8. Picking this up again

1. Read this file, and [the user guide](./User-guide.md) for how today's controls are used.
2. Go through section 5 with Jeff, and find out what happened in HA.
3. Record the decisions here, then in the PRD (§9 for the panel) and the
   [MQTT contract](./mqtt-contract.md) if HA entities change.
4. Only then change the panel (`firmware/src/ui/`) and the dashboard. The dashboard (`mc-aqualink`) is
   stored in HA, and the package is in the `mc-home-assistant` repo.
5. Rewrite the user guide to match.

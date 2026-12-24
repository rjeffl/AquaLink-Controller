# UI recommendations

**Date:** 2026-12-22
**Status:** settled 2026-12-22 and in PRD v0.27. FW-27, FW-28 and HA-10 are built; FW-29, the console app, isn't
**Answers:** Jeff's review notes of 2026-12-22 on [`UI-controls-review.md`](./UI-controls-review.md)

Based on the firmware source, the live HA dashboard and package, and the PRD. Nothing was tested on
hardware for this review.

## 1. Findings that affect the design

| # | Finding | Consequence |
|---|---|---|
| 1 | **The UV-off interlock test can't happen in today's firmware.** When UV turns off, firmware turns the valve relay off in the same pass, so the Viqua contact is never shown to close the valve by itself | Needs a firmware change on the safety path (section 2) |
| 2 | **In `auto`, a panel shutdown doesn't survive a power cut or restart.** The hold isn't saved, so UV and water come back by themselves | Fix before using `auto`, above all for long absences |
| 3 | PRD FR-HA3 and task HA-08 close the valve first, then UV. That's the reverse of your practice | Change both |
| 4 | HA notifies on every UV-off and valve change, planned or not. In `manual`, turning UV off sends two notifications, and the valve one should give the reason "no open request in force" | Section 4, Notifications |
| 5 | 21 of the controller's 25 alerts have no notification setting of their own. They share two "health" levels | Section 4, Notifications |
| 6 | The valve, UV and spare relay 4 switches are exposed to HA's voice assistant | Turn that off. It can be done now |

## 2. One "water system" control, with the interlock test built in

Add one on/off control for the whole system, used by both the panel and HA. The sequence runs in firmware,
because today's firmware closes the valve before HA could observe anything.

**Off:**

0. The confirm prompt says **"Close ball valve first"**, meaning the manual ball valve just downstream of the
   motorized valve. That's your practice today.
1. Wait out the minimum times, with a countdown. (UV on for 15 min, valve open for 60 s.)
2. Turn UV power off and leave the valve relay on.
3. Watch for the Viqua contact to cut the valve's 12 V.
4. Turn the valve relay off once the 12 V is gone, or at a time limit if it isn't.
5. Record the result, such as `Interlock test passed`, or latch a fault if it failed.

**On:** UV on, wait for ready, open the valve. Then the panel and HA show **"Open the ball valve"** for a few
minutes. Until then the house has no water, and nothing else would say why.

The off state is saved, so a power cut or restart can't end it.

The panel shutdown is immediate today. It would use this sequence too, so the panel also needs a way to skip
the wait. I suggest a second confirm during the countdown: `Off now, no test`.

**Approved by Jeff, 2026-12-22, with a 10 s limit.** With a stuck Viqua contact, water could pass an unlit lamp
until the limit. It's an exception to the rule that firmware closes the valve the moment UV isn't ready, so it
needs a PRD change and the same review as FW-03. Check the limit against the real Viqua at cutover. Only a planned
off runs the test: the system control, or UV turned off by itself in `manual`. Faults and mains loss still
close the valve at once.

**The closed ball valve removes that exposure.** It also keeps untreated water out of the house if the motorized
valve doesn't close fully during a long absence. Two limits:

- **The controller can't sense it.** The prompt is a reminder, and nothing in firmware may assume it was done.
- **Shutting down remotely from HA leaves it open.** The 10 s limit is then the protection during the test, and the
  motorized valve is the only shutoff afterward.

The existing check stays: if the Viqua still reads "ready" 5 s after UV goes off, a fault latches. That shows the
Viqua relay moved, but not that its contact cut the valve's power, which is what the test adds.

## 3. Panel

![Proposed panel screens](./img/panel-proposal.svg)

### What's wrong today

- Every page is eight rows of small text, white on black. Red is the only color used.
- There are 16 screens, 12 of them settings.
- `B:off` names what the button will do, but reads like the current state.
- The panel can't switch UV or the valve separately, or clear a warning.

### Proposed

**Overview.** A banner gives the overall state at a glance. Below it are UV, valve, pump and pressure.

| Color | Banner | Tiles |
|---|---|---|
| Green | Water on, no alerts | Pump running |
| Amber | Warning, or waiting with a countdown | UV warming |
| Red | Safety fault or alarm | The part at fault |
| Gray | Off on purpose | Off, closed or idle |
| Blue | | UV on and ready |
| Teal | | Valve powered open |

Blue and teal may look alike through the smoked door, so each tile also has an icon and a word.

**Buttons:**

| Button | On the overview | In the control screen |
|---|---|---|
| A | Info pages | Back, or cancel |
| B | Opens control | Next item (`manual` only) |
| C | Clear, only when there's something to clear | Change, then Yes |

- **Control** offers the water system in `auto`, or UV and the valve separately in `manual`. The selected item
  has a white frame. The confirm screen shows the old and new state
  and the ball valve reminder, and the overview then counts down any wait.
- **Clear** names what it will clear and asks for a second press. It clears latched safety faults and
  acknowledges warnings. A safety fault still clears only here.
- **Info pages** are Alerts, Sensors (pressures, pump, lamp, temperature) and Device (WiFi, IP, firmware, uptime).
- **All 12 settings screens go.** Those settings move to HA and the console.

**Worth trying:** the StamPLC has an RGB status light that the firmware doesn't use. Matching it to the banner
color could be easier to see through the door than the screen. Check that on the bench first.

## 4. Home Assistant

### Overview

- **Add** a "Water system" on/off control at the top. Remove "Request water" and "UV power" from this tab.
- **Add** a status line under it: `On`, `UV warming, 3:12 left`, `Turning off in 8:40`, `Refused: UV fault`.
- **Add** the ball valve reminder to the off confirmation, and "Open the ball valve" after turning on.
- **Add** pressure, and the last interlock test's result and date.
- **Keep** faults, health, valve, UV, pump, flow, water used today, Away and the 24-hour history.
- **Rename** "Acknowledge info alerts" to "Clear alerts". For a safety fault, show "Clear at the panel" instead.

### Status

Good coverage, with these missing: P1, P2, pressure drop and offset, sensor validity, transducer rail,
low-pressure state, the five feature settings, spare relays and inputs, and controller memory. Also
add why UV is off, which the controller publishes but HA doesn't show.

### Configuration

- **Add the 23 controller settings** (UV and valve times, lamp age, pressure limits). They exist in HA but aren't
  on the dashboard, and the note there saying they're coming is out of date.
- **Add a Manual control section** with separate UV and valve switches, shown only in `manual`. Rename
  "Request water" to "Main valve".
- **Allow these from HA, with a confirmation:** control mode, the two after-restart settings, the five feature
  settings, spare enables, and notify or log-only for each non-safety alert. The PRD keeps these local (panel or
  console), so this is a PRD change. None can bypass the interlock or clear a fault.
- **Keep these in the console:** network and passwords, device ID, pressure calibration, Modbus setup and data reset.

### Notifications

- **One level for each alert.** Add the 21 missing ones, and drop the two shared health levels. HA already
  receives each alert's name, severity and reason, so this needs no firmware.
- **Planned changes don't notify.** Add a "Planned shutdown or start" level, `Low` (log only) by default. The
  valve and UV alerts then fire only for unplanned changes. A failed interlock test always alerts.
- **Mute everything:** add an automatic end, such as 4 hours. It's on now with no time limit, and it
  silences safety faults.

## 5. Wireless console

**It is documented,** in [`firmware/README.md`](../firmware/README.md#service-console-and-ota-fw-19), and `help`
lists the commands. The user guide doesn't mention it. It's a password-protected text connection on port 2323,
one session at a time, and USB takes the same commands.

**In normal operation it adds little** once section 4 is done. It matters for setup, calibration, updates and
logs, and for control when HA or WiFi is down.

| Option | For | Against |
|---|---|---|
| **A. Small app on the Mac (recommended)** | No firmware change. Works with HA down, and over USB with WiFi down. Can include updates and guided calibration | Needs the Mac |
| B. The same app inside HA | Works from a phone | Fails when HA is down. Puts the console password in HA |
| C. Web page on the controller | Any phone or computer, nothing to install | Uses scarce memory, and adds a web server to the safety controller |
| D. Custom HA integration | Native HA look | Mostly repeats what MQTT already does. Fails when HA is down |

**For A:** a Python program that opens a page in the browser, reachable only from that Mac. It would have
status, UV and valve controls, alerts, settings, calibration, logs and firmware update, with WiFi or USB as the
connection. `firmware/scripts/ota_upload.py` already talks to the console over WiFi, so it's a starting point. B can
come later from the same code.

## 6. Decisions

All settled with Jeff on 2026-12-22, and recorded in PRD v0.27. Where this page and the PRD differ, the PRD wins.

| # | Question | Decision |
|---|---|---|
| 1 | Everyday control in HA | The whole water system (D37) |
| 2 | Where UV power goes in HA | Configuration, under Manual control |
| 3 | What the panel controls | `auto`: the system. `manual`: UV and valve separately |
| 4 | Control mode once installed | `auto`, set at cutover (D39) |
| 5 | Panel clears warnings | Yes, with C |
| 6 | Panel pages | Overview and three info pages, no settings |
| 7 | Who gets the HA controls | Admin only |
| 8 | Other controls | Section 4 |
| 9 | Interlock test | Approved, 10 s limit (D38) |
| 10 | HA turning on what the panel turned off | No (D37) |
| 11 | Operating settings from HA | Yes, with a confirmation (D40) |

## 7. The work

Plan tasks FW-27 (system control and interlock test), FW-28 (panel screens), HA-10 (dashboard and notifications),
HA-08 (away sequence) and FW-29 (console app).

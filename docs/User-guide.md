# AquaLink user guide

How to run the water system from the panel and from Home Assistant (HA). It describes the firmware as
of FW-30 and the dashboard that goes with it (2026-12-23), with the default times. The times are settings.

## The one rule

**Water flows only when UV is on and the Viqua reports ready.** Nothing on the panel or in HA can
open the valve otherwise. If UV isn't ready, the valve waits or stays closed.

## Quick reference

What the panel's Control screen offers depends on the control mode, which its title shows. `manual` has UV and
the valve separately. `auto` has one water system control.

| I want to | At the panel | In HA (MC AquaLink dashboard) |
|---|---|---|
| Turn everything off | Close the ball valve. **Control**, choose UV (or Water system), **Change**, **Yes** | **Turn system off** |
| Turn everything off at once | The same, then **Control** again: **Off now** | Not available |
| Turn on, in `auto` | **Control**, **Change**, **Yes** | **Turn system on** |
| Turn on, in `manual` | **Control**, UV, **Change**, **Yes**. Then **Control**, **Next** for the valve, **Change**, **Yes** | **Turn system on** |
| Close or open only the valve | `manual` only: **Control**, **Next**, **Change**, **Yes** | `manual` only: **Close valve** or **Open valve**, on the Configuration tab |
| Clear a UV, valve or interlock fault | **Clear**, **Yes** | Not possible, by design |
| Acknowledge other alerts | **Clear**, **Yes** | **Clear alerts** |
| Stop HA from turning the water on | **Control**, **Next** to Panel lock, **Change**, **Yes** | Not possible |
| Unlock | The same | Not possible |

**HA and the panel can each undo what the other did,** unless the panel is locked.

## Before working on the plumbing

1. Close the manual ball valve. That's the real protection.
2. Turn the water system off.
3. **Lock the panel.** Until it's unlocked, HA can't turn on the system, UV or the valve, even after a
   power cut. HA can still turn things off, and the panel works as normal.

**Turn it off before you lock it.** Locking moves nothing, so water that's on stays on. In `auto`, a system that's on
also comes back by itself after a power cut, locked or not. The confirm screen says what's still on: `Water still ON`
means that it's on its way off, so wait for the banner to say `WATER OFF`.

**If `Save failed` is listed,** the controller couldn't store the latest on, off or lock. A power cut could undo it, so
don't rely on the lock until the alert has gone `over`.

A yellow padlock shows on every page of the panel while it's locked, and HA reminds you once a day.

## The panel

### The overview

![Overview screens](./img/panel-overview.png)

The banner gives the overall state, or a countdown. The tiles are UV, valve, pump, and the pressure
before the filter.

| Banner | Meaning |
|---|---|
| Green | Water is on, with no alerts |
| Amber | Waiting for something, or an alert is listed |
| Red | A fault or an alarm, by name |
| Gray | Off on purpose, or the valve is shut |

The small light by the reset switch follows the banner: green, amber, red, or dark for gray.

`--` for the pressure means that the reading is missing or that pressure sensing is off.

### Buttons

The bottom row says what each button does now. A blank label means that the button does nothing.

| Button | Overview and info pages | Control | Asking to confirm |
|---|---|---|---|
| **A** (left) | Info: alerts, sensors, temperature, device, and back | Back | Cancel |
| **B** (middle) | Control | Next item | Cancel |
| **C** (right) | Clear, when there's something to clear | Change the framed item | Yes |

**Every change asks first,** and says what it will do. With no answer in 5 seconds, it cancels. After 60 seconds
without a press, the panel goes back to the overview. A new fault does that at once.

If the panel can't do what you asked, the banner says `NOT DONE` and why.

### Control

![Control and confirm screens](./img/panel-control.png)

The white frame marks the item that **Change** acts on. **Next** moves it, and Panel lock is always last.

### Buzzer

It's on (the `buzzer` setting; the firmware's default is off). A fault beeps every 10 seconds until you press any button, and
a new warning chirps once.

### Info pages

![Info pages](./img/panel-pages.png)

On the alerts page, red is a fault or alarm and amber a warning. Gray ones are `seen` (acknowledged) or `log` (recorded
only). `over` means that the cause has gone away and the alert hasn't been cleared.

The temperature page shows the tank, the UV chamber and the air by the pipes, in °F. These are for information and alerts
only: no temperature moves the valve or switches UV. Anything other than a number means that there's no reading:

| Shows | Meaning |
|---|---|
| `probe open` | The probe is unplugged, or its wire is broken or touching ground |
| `probe shorted` | The probe's two wires are touching, or the probe has failed |
| `no reading` | The sensor module isn't answering, or its 5 V supply is off. Look at the alerts page |
| `--` | Wait: it averages 10 seconds first |
| `off` | Temperature sensing is turned off |

There are no settings on the panel. They're in HA and the service console.

## Turning the system on

1. **UV may wait.** The lamp must have been off for 5 minutes, and that count restarts when the
   controller powers up. The banner counts down: `UV ON IN 4:12`.
2. **UV warms up:** `UV WARMING 3:12`. That's the time left before a fault latches, and it's normally ready sooner.
3. **The valve opens** by itself once UV is ready, if it's been asked to. In `manual` at the panel, that's the second step in
   the table above. You don't need to wait for UV before doing it.
4. **`Open the ball valve`** shows for 5 minutes, if the system had been turned off. The controller can't sense that
   valve, so this is only a reminder.

**After a power cut:** in `auto`, the system comes back by itself unless it had been turned off. In `manual`, UV and the
valve stay off until someone turns them on.

## Turning the system off

- **Close the manual ball valve first if you can.** UV goes off, and the main valve stays open for up to 10 seconds to
  test that the Viqua cuts its power. It normally takes about a second.
- **It can wait up to 15 minutes,** until UV has been on for that long: `UV OFF IN 8:40`.
- **To skip the wait,** open **Control** during the countdown. `Off now` is already chosen. It closes the valve and turns
  UV off at once, without the test.
- **To change your mind** during the countdown, open **Control**, press **Next** to UV or Water system, and
  turn it back on.
- **Working on the plumbing?** Lock the panel too. The banner reminds you: `Plumbing work? Lock first`.
- **Closing only the valve** leaves UV on. It waits until the valve has been open for 60 seconds.

## Faults and alerts

**Safety faults** (UV fault, UV sense fault, valve circuit fault, valve branch fault, interlock fault) close the valve
and latch.

1. Find and fix the cause first. If it's still there, the fault latches again.
   An **interlock fault** means the Viqua didn't cut the valve's power when UV went off: keep the manual ball
   valve closed until that's repaired.
2. At the panel, press **Clear**. The screen names what it will clear, and says whether the valve can open again
   afterward. Press **Yes**.
3. **In `manual`, the valve stays shut after the clear.** Open it from the panel or HA. **In `auto`, it opens by
   itself** when UV is ready, unless the system is off.

**Everything else** (low pressure, sensors, Modbus and so on) doesn't move the valve. These
alerts end when the cause goes away, but stay listed until someone clears them at the panel or
uses **Clear alerts** in HA.

## Home Assistant

- **Status and buttons:** a full-width list with values on the right is status. A half-width tile with a coloured icon
  and an action name, such as **Turn UV off**, is a button, and it asks before it acts.
- **Turn system off** or **on**, on the Overview, controls everything. The line above it says what's happening, such as
  `Turning off in 9 min`, and why a command was refused. After the valve opens, it reminds you for 5 minutes to open
  the ball valve.
- **After a shutdown,** check **Last interlock test** on the Overview. It should say `Passed`, with a new time.
- **The main valve and UV power buttons** are on the Configuration tab under Manual control, shown only in `manual`.
  Each is a request, not a position: check **Valve** and **UV** on the Overview. While a close is waiting, the request
  reads off with the valve still open.
- **While the panel is locked,** the buttons HA would be refused are hidden, and a line with a padlock says how to
  unlock it.
- **Operating settings, features and spare relays** are on the Configuration tab. Each asks before it changes anything.
- **Notifications:** each alert has its own level. A UV or valve change that someone commanded uses **Planned change**,
  which only logs by default. A change nobody commanded uses the valve and UV levels.
- **To stop the controller reporting one alert,** pick it under **Report or only record an alert** on the Notifications
  tab and press **Record only**. **Undo** puts back the controller's default. Safety faults aren't in the list.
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
| `rejected`, `panel_locked` | The panel is locked. Unlock it there: **Control**, Panel lock |
| `rejected`, `interlock: uv_not_ready` | UV is off. Turn the water system on, or UV power first and then the main valve |
| `rejected`, `interlock: uv_fault` (or another fault) | Clear the fault at the panel first |
| `rejected`, `control_mode` | `auto` isn't available in `manual` mode |

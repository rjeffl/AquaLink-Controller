# Panel lock recommendation

**Date:** 2026-12-23
**Status:** decided 2026-12-23 and built in FW-30. PRD v0.30 (FR-A10) and contract revision 15 have the result
**Asked for by:** Jeff, after the HA-10 bench run

The request, in Jeff's words: "functions can be controlled either from HA or the panel anytime, unless the locked at
panel function is enabled."

Based on the PRD, the contract, `firmware/src/logic/interlock.cpp` and the HA-10 bench run. Line numbers are at commit
`2ada04c`.

## 1. The problem with today's hold

An off made at the panel sets a hold by itself (FR-A10, D37). HA can then not turn that item on.

- **Nothing asks.** You find out only when HA refuses.
- **It has two levels.** `system` holds UV and the valve. Turning UV on at the panel changes it to `valve`
  (`interlock.cpp:783`), so HA still can't start the system.
- **Removing it takes several steps.** In `manual`: UV on at the panel, wait for ready, then open the valve at the
  panel. An open that's refused puts the hold back (`interlock.cpp:822`).
- **The box is normally closed** and HA is the main control, so the hold is met rarely and forgotten.

It exists to protect someone working on the plumbing.

## 2. Recommendation

Replace the automatic hold with one explicit lock.

| Topic | Recommendation |
|---|---|
| Normal state | Unlocked. HA, the console and the panel can each turn anything on or off, whoever did it last |
| Setting it | Only at the panel: a **Lock** item on the Control screen, with the usual confirm screen |
| Removing it | Only at the panel, by the same item. One step, whatever UV and the valve are doing |
| What locking moves | Nothing. UV and the valve stay as they are |
| While locked, HA and the console | Can't turn on the system or UV, open the valve or set it to `auto`. `rejected`, `panel_locked` |
| Still allowed from HA while locked | Off and close, always |
| The panel while locked | Works as normal |
| Power cut or restart | The lock is saved |
| Showing it | A lock on every panel page. One HA line: "Locked at the panel. To unlock: Control, Lock" |
| Forgetting it | An HA reminder while it stays locked, for example daily |
| Forgetting to set it | After an off at the panel, the panel says "Lock before working on plumbing" |

## 3. What must not change

- A latched safety fault clears only with the panel button. The lock neither clears nor blocks that.
- The valve opens only through the interlock, and the Viqua contact still governs.
- Off is saved. No boot, reset, mains return or mode change turns the system back on.
- "Off now, no test" at the panel still works at once.
- HA and the console never get an unlock command.

## 4. The trade-off

Today, an off at the panel protects someone working on the plumbing without any further step. With the lock, they have
to remember it. The reminder in section 2 helps, but the closed ball valve is the real protection.

## 5. Decisions for Jeff

Decided 2026-12-23. Jeff took the recommendation on 2, 3 and 4, and chose **unlocked** on 1.

| # | Question | Recommendation |
|---|---|---|
| 1 | If the saved record can't be read, start locked? | Yes: off and locked, and say why. The controller can't know whether someone had locked it |
| 2 | Locked with the system on in `auto`: may it still come back by itself after a power cut or UV recovery? | Yes. The lock stops commands, not the automatic control. To work on the plumbing, turn it off, then lock |
| 3 | Do the operating settings and spare relays stay available from HA while locked? | Yes. None of them can turn on UV or open the valve |
| 4 | How often should HA remind? | Daily |

## 6. Work

1. **PRD:** change FR-A10, FR-UI4, D37 and D39, and bump the version.
2. **Contract:** new revision. `state/system` gets `locked` (true or false) in place of `panel_hold`, and the reason
   `panel_locked` replaces `panel_hold`. Update `closed_reason`, §4.1, §4.2 and §4.2b.
3. **Firmware, safety path, reviewed as for FW-03:**
   - `interlock.cpp`: remove `setHold` from the panel's off, close, on and open paths. Check the lock at the start of
     `uvCommand`, `valveCommand` and `systemCommand`, for non-panel sources only.
   - `interlock.cpp:384`: a hold blocks the valve today. The lock must not, or locking would close an open valve.
   - `closed_reason` `panel_shutdown` and the UV-off reason (`:506`, `:1022`) come from the hold. They need another
     source, or to go.
   - Saved modes record (`controller.cpp`, version 2) and the warm-reset record (`warm_reset.cpp`, byte 43): new
     versions. An old hold becomes off and unlocked.
   - Panel: the Lock item, the lock on every page, the reminder. Event log: locked and unlocked.
   - The console's status line, and `scripts/panel_preview.cpp`.
4. **HA:** drop the hold conditions and notes from the buttons, add the lock line and reminder, and update
   `aqualink_water_system_status`. Release it with the firmware, since `panel_hold` disappears.
5. **User guide:** replace the "only at the panel" rule.

## 7. Tests

- **Host:** off at the panel then on from HA is accepted. Each on and open from HA and the console is refused while
  locked, and each off is accepted. Locking moves no relay in any phase, including the interlock test. The lock
  survives a cold boot, a warm reset and the record upgrade. An unreadable record starts off and unlocked (decision 1). A latch
  still clears only at the panel, locked or not.
- **Bench:** the same from the live dashboard and the panel, plus a power cut while locked.

**When:** before BN-09, so that the full-build test and the soak run the final behavior.

# Commissioning records

Site work on the live water system: as-is records, the rollback procedure, cutovers,
calibration and baselines. One file per task, `<task-id>.md`, plus `rollback.md` from
DP-01. Tasks are defined in the [implementation plan](../Implementation-plan.md).

Every task here that touches the live system starts with a written step list, including how
the manual gate valves isolate the house while the motorized valve is unpowered.

## Template

```markdown
# DP-xx <title>

**Date:**
**Firmware:** commit or build
**Result:** complete / partial / rolled back

## Step list
The plan as written before starting, ticked off as run.

## Measurements
Calibration constants, baselines, currents, and anything recorded.

## Deviations
What differed from the plan, and why.

## Outcome
What this settles in the PRD, and what's next.
```

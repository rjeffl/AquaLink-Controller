# Bench records

One file per bench task: `<task-id>.md`, such as `BN-03.md`. Tasks are defined in the
[implementation plan](../Implementation-plan.md).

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

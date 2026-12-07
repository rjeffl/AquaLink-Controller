# AquaLink-Controller

ESP32 (M5Stack StamPLC) controller for a home well water system. See README.md for status.

## Working on a task

- Work comes from `docs/Implementation-plan.md`. Each session takes one task ID, reads that
  task and the PRD sections it names, and ends in one branch and PR named after the task
  (for example `fw-03-interlock`). Tick the task's checkbox in the plan in the same PR.
- The valve path is safety-critical (PRD §5.4, §5.5, FR-A6, FR-A7). Never add a way to
  clear a latched safety fault other than the panel button, and never let firmware hold the
  valve open around the Viqua interlock.
- Pure logic goes in Arduino-free modules with `env:native` tests (FR-DX4).

## Docs

- Update `docs/AquaLink-PRD.md` in place and bump its **Version** line, with a short change
  note at the top. Don't add versioned copies; old versions live in `docs/archive/` and git.
- Bench results go in `docs/bench/<task-id>.md`, site results in
  `docs/commissioning/<task-id>.md`, using the template in each folder's README.
- When a result answers a PRD open question (§17), closes a decision (§14) or retires a risk
  (§15), fold it into the PRD (task DOC-01).

## Home Assistant

HA-side work lives in the separate `mc-home-assistant` repo
(`packages/mc_aqualink_package.yaml`). Follow its rule: run `scripts/sync-from-ha.sh` and
commit before editing files on the `/Volumes/config` share. The `ha-prod` MCP server reads
live state and history.

## Installed equipment

The MIPAN transducers, U.S. Solid valve, Viqua D4+ and Droplet are installed in the live
water system and stay there. Bench work uses a spare MIPAN, a voltage source and a dummy
valve load. Anything that touches the live system is a DP task with a written step list.

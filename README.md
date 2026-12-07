# AquaLink
Esp32 based controller dubbed AquaLink which monitors and controls home well-based water system

## Status

Design is complete (PRD v0.7). Work follows the [implementation plan](docs/Implementation-plan.md),
which puts the motorized valve first:

- **Phase 1A:** valve and UV control move to AquaLink; the Zen17, Z-Wave switch and Mimo2+
  come out together.
- **Phase 1B:** pressure firmware on the transducers rewired at 1A.
- **Phases 2–3:** pump current, power, flow analytics, then alerting.

**Start here:** BN-00, IF-01 and FW-01 have no dependencies and can run in parallel. Tick
each task's checkbox in the plan when it's done.

## Documents

- [PRD](docs/AquaLink-PRD.md) — the single current PRD. Its version is in the header; git history holds every revision.
- [Implementation plan](docs/Implementation-plan.md) — the PRD broken into session-sized tasks across firmware, bench, HA and deployment
- [MQTT and interface contract](docs/mqtt-contract.md) — every topic, payload, command, alert and HA entity, with the Phase 1A subset marked
- [Hardware selection v0.4](docs/Hardware-selection-v0.4.md) and [Arduino Opta evaluation](docs/Arduino-Opta-Lite-evaluation.md) — analysis behind the PRD's hardware decisions
- [Bench records](docs/bench/) and [commissioning records](docs/commissioning/) — results of bench and site tasks
- [Archive](docs/archive/) — superseded PRD versions (v0.1–v0.3) and the v0.2 review, kept for reference

Update `docs/AquaLink-PRD.md` in place and bump its **Version** line; don't add new versioned copies.

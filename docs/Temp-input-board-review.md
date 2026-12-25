# Temperature input board review

**Date:** 2026-12-25
**Status:** design reviewed and laid out for perfboard. Not built or tested yet
**For:** the thermistor dividers in [PRD](./AquaLink-PRD.md) §6.2 (D33), used from BN-09 step 6

The board holds the three dividers for the temperature probes and plugs into the Waveshare's AI6 to AI8 screw
terminals. The design is a perfboard prototype with one capacitor per channel.

The review covered the KiCad project `Temp-Input-Board-Perf`. Its result is a second project,
`Temp-Input-Board-Perf-Grid`, with every part on a 0.1" grid. Both are kept outside this repo.

## 1. Result

The circuit matches PRD §6.2. The first layout passed ERC and DRC, but most parts fell between perfboard holes, by up
to 1.2 mm. The grid copy fixes that, with the same connections.

| Component side | Solder side (mirrored, as seen when wiring) |
|---|---|
| ![Component side of the perfboard layout](./img/temp-input-board-component.png) | ![Solder side of the perfboard layout, mirrored](./img/temp-input-board-solder.png) |

Circles are perfboard holes and blue lines are wires on the solder side. The board is 18 × 13 holes, about 46 × 33 mm,
and extends about 29 mm past the J1 pins.

## 2. Connections

**The board's resistor numbers aren't the PRD's.** PRD §6.2 calls the 1 kΩ resistor R1 and the 10 kΩ resistor R2, for
every channel. On the board:

| Channel | Probe | Probe socket | 1 kΩ (PRD R1) | 10 kΩ (PRD R2) | 100 nF (PRD C1) | J1 pins, − and + |
|---|---|---|---|---|---|---|
| AI6 | Tank | J2 | R2 | R1 | C1 | 1 and 3 |
| AI7 | UV chamber | J3 | R4 | R3 | C2 | 5 and 7 |
| AI8 | Pipe air | J4 | R6 | R5 | C3 | 9 and 11 |

- **J1** is a straight 0.1" header. The odd pins are 5.08 mm apart, and Jeff's mock-up lined up with the Waveshare's
  terminals. The even pins are unused and clipped on the end that mates.
- **J5** is the 5 V input: +5 V on the upper pin, GND on the lower one, as the component-side view shows.
- **The order matches** Waveshare's drawing and the unit in the enclosure: AI6−, AI6+, AI7−, AI7+, AI8−, AI8+. J5
  overhangs past AI8, and the AI5 and RS485 terminals stay clear.

## 3. Changes from the first layout

- Every part is on the grid. Pads are within 0.04 mm of a hole.
- Wires run straight between holes, on one side, with no crossings.
- The capacitors sit two rows from J1, to clear the header.
- The board is labeled with the channels, J5's polarity and the side J5's wires enter.

J5 keeps its original orientation. KiCad's outline shows its openings facing R6, but that part is a placeholder. The real
terminal module is symmetrical, so **fit it with the openings toward the outer edge**.

## 4. Checks

Run with KiCad 10.0.8 on the grid copy:

| Check | Result |
|---|---|
| ERC | Clean |
| Unconnected pins, and board against schematic | None, no differences |
| Connections against the first design | Same |
| DRC | Two courtyard overlaps: R2 with J3, and R4 with J4 |

By their footprint dimensions, those parts still clear each other by about 0.4 mm. Test-fit them before soldering.

## 5. Before and during the build

- **Choose J1's side.** Both sides keep the terminal order:

  | J1 pins point out of | Components face | Board extends | Check |
  |---|---|---|---|
  | Component side (as drawn) | The Waveshare | Toward the lid | Lid clearance, and the parts nearest J1 against the terminal block. The gap is about 2.5 mm |
  | Solder side | The enclosure wall | Toward the mounting plate | Sockets, plugs and wires against the wall, and about 29 mm of depth behind the terminals |

- **All six resistors are measured** (Jeff, DMM, 2026-12-25), and all are within 1 %. **Don't enter the 10 kΩ values as
  R2:** the Waveshare's input resistance is in parallel, and with the bare values the probes read about 7 °F low at room
  temperature. The effective R2 comes from a 9.92 kΩ resistor fitted in place of each probe, as
  ratio / (1 − ratio) × (R1 + 9,920 Ω):

  | Channel | 1 kΩ (PRD R1) | 10 kΩ (PRD R2) | Ratio to AI3 | Effective R2 | Implied input resistance | Console command |
  |---|---|---|---|---|---|---|
  | AI6, tank | R2, 991 Ω | R1, 9.93 kΩ | 0.4252 | 8,071 Ω | 43 kΩ | `cal tank 991 8071 confirm` |
  | AI7, UV chamber | R4, 995 Ω | R3, 10.08 kΩ | 0.4265 | 8,117 Ω | 42 kΩ | `cal uv_chamber 995 8117 confirm` |
  | AI8, pipe air | R6, 994 Ω | R5, 10.01 kΩ | 0.4239 | 8,031 Ω | 41 kΩ | `cal pipe_air 994 8031 confirm` |

- **J5's holes** probably need drilling to about 1.3 mm. It depends on the module's pins.
- **Take J5's 5 V from the node AI3 measures.** The firmware uses the ratio to AI3, so that rail drift cancels (FR-T2).
- **Leave the Waveshare's AI6 to AI8 jumpers open** (voltage mode). A fitted jumper puts 499 Ω across the 10 kΩ resistor.
- **Support the board or tie down its cables.** Otherwise six header pins carry the board, three probe cables and the 5 V
  wires.
- **The spare 10 µF position** in PRD §6.2 (C2) isn't on this board. If the bench shows noise, add the capacitor across
  the 100 nF one.

## 6. Expected readings

Calculated for a 5 V rail, a 10 kΩ, β 3950 probe and AI6's effective R2 of 8,071 Ω (§5):

| Probe | AIN voltage |
|---|---|
| Open | 0 V |
| 32 °F | 0.95 V |
| 77 °F | 2.12 V |
| 120 °F | 3.15 V |
| Shorted | 4.45 V |

Checked on the bench 2026-12-25, with the three probes together for 10 minutes beside a Klein DMM's temperature probe
reading 68 °F: tank 69.6 °F, UV chamber 69.5 °F, pipe air 69.2 °F. Moving the 9.92 kΩ resistor from J2 to J4 also showed
that J2 is AI6, J3 is AI7 and J4 is AI8.

Resistor and fault checks for BN-09 step 6, on J2 (tank), 2026-12-25:

| Fitted on J2 | Expected | Read |
|---|---|---|
| 9.92 kΩ | Sets the calibration (§5) | Effective R2 8,071 Ω |
| 32.9 kΩ | 32.7 °F | 32.5 °F |
| Nothing | Open fault, 0 V | `open`, 0 V |
| Jumper wire | Short fault, 4.45 V | `short`, 4.453 V |

The other two channels didn't move. With 32.9 kΩ fitted, the unit also raised `freeze_risk` ("tank below 40 F").

## 7. Still open

- PRD §13.1 describes the board as having screw terminals. The probes now use 2-pin JST XH sockets, and only the 5 V input
  has a screw terminal. Fold this into the PRD at its next revision.

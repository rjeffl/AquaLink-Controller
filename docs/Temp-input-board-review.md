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

- **Measure all six resistors** before fitting them. The values are the starting constants (PRD §6.2).
- **J5's holes** probably need drilling to about 1.3 mm. It depends on the module's pins.
- **Take J5's 5 V from the node AI3 measures.** The firmware uses the ratio to AI3, so that rail drift cancels (FR-T2).
- **Leave the Waveshare's AI6 to AI8 jumpers open** (voltage mode). A fitted jumper puts 499 Ω across the 10 kΩ resistor.
- **Support the board or tie down its cables.** Otherwise six header pins carry the board, three probe cables and the 5 V
  wires.
- **The spare 10 µF position** in PRD §6.2 (C2) isn't on this board. If the bench shows noise, add the capacitor across
  the 100 nF one.

## 6. Expected readings

Calculated for a 5 V rail and a 10 kΩ, β 3950 probe, ignoring the Waveshare's input impedance:

| Probe | AIN voltage |
|---|---|
| Open | 0 V |
| 32 °F | 1.12 V |
| 77 °F | 2.38 V |
| 120 °F | 3.39 V |
| Shorted | 4.55 V |

## 7. Still open

- Build the board, then run BN-09 step 6 with resistors in place of the probes.
- PRD §13.1 describes the board as having screw terminals. The probes now use 2-pin JST XH sockets, and only the 5 V input
  has a screw terminal. Fold this into the PRD at its next revision.

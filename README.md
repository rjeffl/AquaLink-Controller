# AquaLink

AquaLink is an ESP32 controller for a home well-water system. It watches the well pump,
the filters and the UV disinfection unit, drives the shutoff valve that feeds the house,
and reports everything to [Home Assistant](https://www.home-assistant.io/) over MQTT. Its
safety logic runs on the controller itself, so the water system stays protected when Home
Assistant, the MQTT broker or WiFi is down.

It replaces a mix of off-the-shelf parts (a Z-Wave switch, a Zooz Zen17 relay, a Mimo2+
module and scripts on a separate home-automation server) with one purpose-built panel.

## What it does

```
Well pump ──► pressure tank ──► [P1] ──► sediment filter ──► carbon filter ──► [P2]
                                                                                 │
              House ◄── flow meter ◄── motorized shutoff valve ◄── UV disinfection
```

- **Keeps untreated water out of the house.** The valve opens only when the UV unit
  reports ready. The UV unit's own ready contact sits in the valve's power path, so a
  firmware bug can't hold the valve open around it. Safety faults latch and clear only from
  a button on the panel, never remotely.
- **Measures pressure before and after the filters.** Two pressure transducers show pump
  cycles, tank drawdown and filter clogging (pressure drop normalized for flow), so
  cartridges are changed when they need it rather than on a calendar.
- **Watches the pump.** A current transformer on the pump circuit catches short cycling,
  dry running, overload and long run times that the pressure switch alone can't show.
- **Alerts on trouble.** Low pressure, UV faults, lamp age, freezing temperatures, likely
  leaks (the pump running with no metered flow, or pressure decaying while idle) and loss
  of mains power each raise an alert with a plain-language reason, rolled up to one
  `ok` / `attention` / `fault` status.
- **Fits into Home Assistant.** Devices and entities appear through MQTT Discovery. HA keeps
  long-term history, runs the dashboards and sends notifications. AquaLink keeps working
  without it.
- **Has a local panel.** A small display and buttons show status and faults on site, and
  are the only way to clear a latched fault.

## Hardware

- **Controller:** [M5Stack StamPLC](https://docs.m5stack.com/en/core/StamPLC) (ESP32-S3,
  relays, isolated inputs, display), in a wall-mounted panel with a 12 V supply on a UPS.
- **Sensors:** Honeywell MIPAN 0–100 psi transducers (0.5–4.5 V) through a Waveshare
  RS-485 Modbus analog module, and a solid-core current transformer on the pump.
- **Controlled equipment:** a 12 V motorized ball valve and a Viqua UV system, whose ready
  contact gates the valve.
- **Flow:** a Droplet ultrasonic flow meter, read from its own MQTT feed.

The [hardware selection notes](docs/Hardware-selection-v0.4.md) explain each choice.

## Status

Design is complete and firmware is in progress. Work follows the
[implementation plan](docs/Implementation-plan.md), which puts the valve first:

- **Full build:** all the firmware is finished, tested and soaked on the bench as one image.
- **Phase 1A:** the panel goes in with every sensor wired. Valve and UV control move to
  AquaLink, and the old relay modules come out.
- **Phase 1B:** pressure monitoring is calibrated and activated.
- **Phases 2–3:** pump current, power and flow analytics are activated, then alerting.

Each task in the plan is ticked when its pull request merges.

## Repository layout

| Path | Contents |
|---|---|
| [`firmware/`](firmware/) | PlatformIO project for the StamPLC, with host-side unit tests |
| [`docs/User-guide.md`](docs/User-guide.md) | Running the system from the panel and Home Assistant |
| [`docs/UI-controls-review.md`](docs/UI-controls-review.md) | Every panel and HA control as of 2026-12-21; its decisions are settled |
| [`docs/AquaLink-PRD.md`](docs/AquaLink-PRD.md) | Product requirements: the single source of truth for behavior |
| [`docs/Implementation-plan.md`](docs/Implementation-plan.md) | The PRD broken into session-sized tasks |
| [`docs/mqtt-contract.md`](docs/mqtt-contract.md) | Every MQTT topic, payload, command, alert and HA entity |
| [`docs/bench/`](docs/bench/), [`docs/commissioning/`](docs/commissioning/) | Results of bench and on-site tasks |
| [`docs/archive/`](docs/archive/) | Superseded PRD versions, kept for reference |

The Home Assistant side (MQTT broker setup, dashboards, notifications) lives in a separate
Home Assistant configuration repository.

## Building

```bash
cd firmware
pio test -e native                                   # host unit tests
pio run -e stamplc                                   # device image
pio run -e stamplc -t upload --upload-port <port>    # flash over USB
```

WiFi, broker and console credentials live in the controller's flash (NVS), not in the
image. For bench provisioning, copy
[`firmware/src/secrets.example.h`](firmware/src/secrets.example.h) to
`firmware/src/secrets.h`, which git ignores. See [`firmware/README.md`](firmware/README.md)
for more.

## Safety

AquaLink controls drinking water for a real house. It's a personal project, shared as a
reference and not as a product. If you adapt it, keep the UV interlock in hardware, test
on a bench before touching a live system, and follow your local plumbing and electrical
codes. The software comes with no warranty; see the license.

## License

[MIT](LICENSE). Third-party code and libraries keep their own licenses: see
[`firmware/THIRD-PARTY.md`](firmware/THIRD-PARTY.md) and PRD §16.

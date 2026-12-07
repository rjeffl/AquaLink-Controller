# Arduino Opta: suitability for AquaLink

**Date:** 2026-11-16 (revision 2)
**Evaluated against:** [PRD v0.3](./archive/AquaLink-PRD-v0.3.md), the StamPLC + StamPLC AC + Waveshare 8CH (B) design
**Parts:** Arduino Opta Lite (AFX00003, about $151), Opta RS485 (AFX00001), Opta WiFi
(AFX00002, about $199). Finder / Arduino Pro.

> **Revision 2.** Revision 1 judged the Lite a poor fit. Three answers changed the
> assessment:
> - **Ethernet is available.** The rack is about 25 ft away through a drop ceiling, and
>   Wi-Fi isn't a hard requirement.
> - **UL listing is peace of mind only**, not a requirement for home use.
> - The question of whether the software restart is a showstopper is answered below.
>
> The variant to compare is now the **Opta RS485**, not the Lite.

## Verdict

**The Opta RS485 with the Waveshare 8CH (B) is a credible alternative to the StamPLC,
roughly at parity.** It isn't clearly better, so it doesn't justify reopening D2 on its own.

- **The Lite on its own is still not a fit.** Its built-in analog inputs (±5 %) can't support
  the filter ΔP goal (G4), and it has no RS-485 to carry the Waveshare.
- **The Opta RS485 has Ethernet and RS-485 and leaves out only the Wi-Fi.** The Waveshare
  carries over unchanged, along with its 0.3 % accuracy, its differential inputs and the
  §6.2 bench plan. The MQTT design carries over on Ethernet.
- **Trade against the StamPLC:**
  - *You give up* the display and GateLink's tested board layer.
  - *You gain* relays that should drop on any CPU reset, comfortable margin on 12 V inputs, a
    base relay that switches the Viqua's mains directly, a fast ADC for the Phase 3
    pump-current path, more RAM, and sturdier industrial hardware.
- **Decision rule:** let the StamPLC bench work decide. Switch to the Opta RS485 if the
  StamPLC fails any of these:
  - input dropout margin (FR-DI2, RISK-7)
  - relay hold through a CPU reset (FR-A7, RISK-8)
  - GPIO.EXT compatibility with the AC module (RISK-9)

  Otherwise stay. To decide without bench data, choose based on whether you value the local
  display or reset-safe relays more.

## Key specs

From Arduino's collective datasheet (AFX00001/2/3, rev. 12, modified 2026-11-13). The three
variants share all hardware except communications.

| Area | All Opta variants |
|---|---|
| MCU | STM32H747XI, Cortex-M7 480 MHz + Cortex-M4 240 MHz; 2 MB flash, 1 MB RAM |
| Storage | 16 MB QSPI flash, shared with the manufacturer's internal use; USB-C host mode for a memory stick. No microSD |
| Supply | 12–24 VDC (10.2–27.6 V permitted), 0.6–2 W at 12 V |
| Inputs | 8, each digital **or** 0–10 V analog. 8.9 kΩ impedance. Not isolated: referenced to the supply's "−" terminal |
| Digital input | 0–24 V; V_IL max 4.46 V, V_IH min 6.6 V; 1.12 mA at 10 V; 4.5 kHz |
| Analog input | 0–10 V, 12–16 bit configurable, 166 µV LSB, **accuracy ±5 %, repeatability ±2 %**; 10 µs acquisition. It's the STM32's own ADC behind a divider |
| Relays | 4 × NO (SPST), 10 A / 250 VAC; AC15 500 VA; DC1 10 A at 24 V; minimum load 300 mW (5 V / 5 mA); 6 ms on / 4 ms off. No short-circuit protection (external fuse required) |
| UI | 1 user button, 1 reset button, 4 status LEDs. **No display** |
| RTC | Retains about 10 days without power; NTP over Ethernet |
| Security | ATECC608B secure element |
| Expansion | Proprietary AUX port, up to 5 Opta modules |
| Environment | −20 to 50 °C, IP20, pollution degree 2 |
| Listings | cULus (UL 61010-2-201), CE, FCC (Class A), UKCA, ENEC, CB |
| Programming | Arduino (C++) or IEC 61131-3 via Arduino PLC IDE |
| Size | 70 × 88.8 × 56.8 mm; 4 DIN modules |

| Communications | Lite (AFX00003) | RS485 (AFX00001) | WiFi (AFX00002) |
|---|---|---|---|
| Ethernet 10/100 | ✅ | ✅ | ✅ |
| RS-485, half-duplex, no internal termination | — | ✅ | ✅ |
| Wi-Fi 2.4 GHz / BLE | — | — | ✅ |
| LED above the user button | — | — | ✅ |

The variant files in `ArduinoCore-mbed` map `RELAY1..4` to MCU pins D0–D3 (`PI_6` etc.) and
`A0..A7` to STM32 ADC channels. That confirms the relays have no I/O expander and the analog
inputs use the MCU's internal ADC.

## Requirement-by-requirement fit (Opta RS485 + Waveshare)

Legend: ✅ meets or improves · ⚠️ workable with added parts or changes · ❌ doesn't meet

### Architecture and platform (§4)

| Item | Fit | Notes |
|---|---|---|
| RS-485 to the Waveshare (§6.2, §6.3) | ✅ | Add 120 Ω termination at the Opta end. The Lite would need a different analog path (see "Lite analog options") |
| Network / MQTT (§4.1, §8) | ✅ | Ethernet to the rack, about 25 ft through the drop ceiling. It's better than Wi-Fi here: no reconnect handling and no RF problems in a utility room. FR-A1–A3 are unchanged |
| Controller power (§6.5) | ⚠️ | No AC module. Add a 12 or 24 V DIN supply on the UPS. It can also feed the Waveshare (7–36 V) and the CT transducer loop |
| Firmware baseline (§4.5, D18) | ⚠️ | The GateLink board layer and the pinned ESP32 toolchain don't transfer. See "Software restart" below |
| Core / toolchain | ⚠️ | Arduino's Mbed-based core, frozen now that Arm has ended Mbed OS, or its Zephyr-based replacement, which supports the Opta from v0.3.2 and is still beta. Build with Arduino CLI; PlatformIO's `opta` board has reported problems. There's no on-board debug probe |

### Safety I/O (§5.4, §5.5, §6.6)

| Item | Fit | Notes |
|---|---|---|
| Viqua AC power (FR-UV1) | ✅ | A base relay switches 120 VAC directly (AC15 500 VA, well above the D4+ ballast). Fuse it externally |
| Valve 12 V via relay (FR-V1) | ✅ | 12 V at about 0.4 A is well inside DC1 and above the 300 mW minimum. Put it on the **other terminal block** from the mains relay (relay 3 or 4 vs relay 1). The datasheet doesn't state contact-to-contact isolation for mixing SELV and mains, so verify that with Finder |
| Relays off on CPU reset (FR-A7, RISK-8) | ✅ likely | Relays are on direct GPIO, and STM32 GPIOs go high-impedance on any reset, so a watchdog or panic reset should drop them. That's structurally better than the AW9523B latch. Not confirmed by documentation: bench-test it with a forced watchdog reset and while in the bootloader. Keep FR-A7's early relay-off write anyway |
| DI margin at 12 V (FR-DI2, RISK-7) | ✅ | V_IH min 6.6 V gives about 5 V of margin at 12 V, compared with the EL3H4's thin margin. Run the dropout test, but buffering is unlikely to be needed |
| Input isolation (FR-DI1, §6.5) | ⚠️ | Inputs aren't isolated. The valve supply's 0 V and the mains-sense adapter's 0 V tie to the controller's 0 V. The PRD's sourcing scheme still works. That's acceptable with every field supply at SELV, and with analog on the Waveshare's isolated RS-485 interface, noise on the pressure readings isn't a concern |
| Physical fault clear (FR-UV6, FR-UI3) | ⚠️ | A confirm-guarded long press on the user button, or a dedicated external pushbutton on a spare input |
| Latched faults across reboot (FR-UV7) | ✅ | KVStore or flash on the STM32 |

### Analog acquisition (§5.1, §5.6)

| Item | Fit | Notes |
|---|---|---|
| P1, P2, 5 V rail, pump current | ✅ | Unchanged on the Waveshare (B). RISK-1 and the §6.2 bench plan stand |
| Phase 3 fast pump-current path (§6.4) | ✅ | A raw CT, rectified or biased into a 0–10 V base input, sampled at kHz on the internal ADC. There's no GPIO.EXT question, which retires RISK-9. Envelope timing doesn't need absolute accuracy |
| Base inputs for precision analog | ❌ | ±5 % of a 10 V scale is ±0.5 V, about **±12 psi** on the MIPAN's 0.5–4.5 V span. Repeatability of ±2 % is about **±5 psi**. Calibration and auto-zero remove static error but not repeatability, and filter ΔP is a few psi. Don't use them for pressure |

### I/O count

With the analog on the Waveshare, the Opta's 8 base inputs carry only the digital signals:

- DI 1–4 as in the PRD: valve 12 V, Viqua NC, mains, legacy pump switch
- An external fault-clear pushbutton
- The Q3 valve-supply sense
- A VIN monitor through a divider (FR-PW7)
- The Phase 3 fast pump-current path

That's all 8, with none spare. Leak sensors would need an Opta digital expansion
(D1608E/D1608S) or Waveshare channels.

### Power, UI and diagnostics (§5.7, §9, §11)

| Item | Fit | Notes |
|---|---|---|
| Mains sense, mains-loss shutdown, ride-through (FR-PW1–6) | ✅ | Plain DI and timing |
| Enclosure temperature and supply voltage (FR-PW7) | ⚠️ | No LM75 or INA226, and no exposed I²C. VIN goes on a base input through a divider. Temperature can be a thermistor or a 0–10 V transmitter on a spare Waveshare channel |
| Local display (FR-UI1, FR-UI2) | ❌ | See "Losing the display" |
| Panel shutdown and enable (FR-UI4) | ⚠️ | User button with LED feedback |
| SD logging, high-rate capture (FR-A2, FR-DX3) | ⚠️ | No microSD. Use the 16 MB QSPI (shared) or a USB stick. A 5-minute capture at 25 Hz is small; kHz pump captures need a ring buffer in RAM, then a summary |
| Watchdog (FR-A4) | ✅ | STM32 independent watchdog |
| RTC (§7.4) | ⚠️ | Holds about 10 days unpowered. That's fine behind the UPS and generator, with NTP over Ethernet |
| OTA (D11) | ✅ | Supported |

## Losing the display

The display does more than help with debugging. Without it:

- **Fault clear is blind.** FR-UV6 deliberately requires a person at the panel. With LEDs
  only, they can't see which fault is latched or why without a phone. That's worst with the
  network down, which is the case G2 is about. This matters less than it might, because the
  UV fault is diagnosed on the Viqua's own LCD, which is FR-UV6's stated rationale.
- **Confirm-guarded actions run on one button.** Fault clear and panel shutdown/enable
  (FR-UI3, FR-UI4) become press-and-hold patterns. That's workable, but it's easier to clear
  the wrong thing or misread the state.
- **The guided away and return prompts** (FR-HA3, FR-HA4) move to HA and the phone. That's
  acceptable, because neither has to work with the network down.
- **There's no local view of values or config** (FR-C1). HA covers this.
- **Adding a display is expensive.** With no exposed I²C and a proprietary expansion port, a
  display means an Ethernet HMI panel.

Mitigation: four status LEDs for OK, UV warming, latched fault and valve open, with a printed
legend on the enclosure and HA for everything else. **For home use this is a moderate loss,
not a showstopper.** The PRD's UI section (§9) would need rewriting around it.

## Software restart

The restart is a cost, not a showstopper.

- **There's no firmware yet.** The repo is at the PRD stage (Phase 0), so what's lost is
  GateLink's tested board layer and existing ESP32 experience, not working AquaLink code.
- **The Opta's board layer is much thinner.** Relays and inputs are plain pin reads and
  writes, with no I/O expander, LCD or SD driver. Most of GateLink's board layer exists to
  handle StamPLC complexity the Opta doesn't have.
- **Most of the code is portable:**
  - the interlock state machine, diagnostics, and pump and pressure logic
  - Droplet handling
  - MQTT and HA discovery, using `EthernetClient` in place of `WiFiClient`
  - the `env:native` host-side unit tests
- **More memory headroom.** 1 MB of RAM compared with the ESP32-S3's roughly 512 KB of
  internal SRAM and no PSRAM, which helps the high-rate capture buffers.
- **The platform is the real software risk.** You'd start a long-lived project on either a
  frozen Mbed core or a beta Zephyr core. A frozen core is acceptable for a LAN-only
  appliance that rarely changes. Debugging is serial logging over USB only, and PlatformIO
  support is unreliable, so the build moves to Arduino CLI while host tests stay under
  PlatformIO `native` or CMake.

## Lite analog options

Only relevant if the Lite (no RS-485) were chosen anyway:

| Option | Accuracy | Cost | Notes |
|---|---|---|---|
| Base inputs | ±5 % | — | Unusable for ΔP |
| Opta Ext A0602 | ±1 % (voltage), 16-bit | about $195–229 | 6 AI, 0–10 V or 0/4–20 mA (2 also RTD). Per-channel conversion rate over the AUX bus isn't published |
| Waveshare via an RS-485-to-Ethernet gateway | 0.3 % | about $25 + gateway | Modbus TCP at 25 Hz adds latency and jitter to the timing-sensitive pump and pressure path |

The Opta RS485 makes all of these unnecessary.

## Comparison summary

| | StamPLC + AC + Waveshare | Opta RS485 + Waveshare |
|---|---|---|
| Pressure and pump analog | Waveshare | Waveshare (same) |
| Network | Wi-Fi | Ethernet |
| Viqua mains switching | AC module relay | Base relay |
| Relays on CPU reset | Hold (AW9523B); FR-A7 write required | Should drop (direct GPIO); bench-verify |
| 12 V input margin | Thin (EL3H4); may need buffering | About 5 V |
| Input isolation | Opto-isolated | None |
| Display and buttons | 1.14" LCD, 3 buttons | 4 LEDs, 1 button |
| Phase 3 fast path | GPIO.EXT, with an AC-module conflict (RISK-9) | Base input, no conflict |
| Temperature / VIN sensing | LM75, INA226 on board | External parts and inputs |
| Logging | microSD | QSPI or USB stick |
| Firmware base | GateLink layer, proven toolchain | New, thin board layer; Mbed frozen or Zephyr beta |
| UL listing | No | cULus (peace of mind only) |

## Recommendation

1. **Keep D2 (StamPLC) for now, and record the Opta RS485 + Waveshare as the named fallback**
   in PRD §4.4 or §15, tied to the outcome of RISK-7, RISK-8 and RISK-9.
2. **Run the StamPLC bench tests already planned for Phase 0.** If any of the three fails,
   switch rather than buffer or work around it.
3. **Optional:** buy one Opta RS485 for the same bench session. Test the relay state through
   a forced watchdog reset and in the bootloader, and confirm Modbus RTU to the Waveshare at
   115200 baud and 25 Hz.

## Open questions

1. Opta RS485 (AFX00001) price and availability. Not checked; it should fall between the Lite
   and the WiFi.
2. What do Opta relays do during reset and bootloader entry? Nothing official was found.
3. Is contact-to-contact isolation sufficient for mixing 120 VAC and 12 V SELV on adjacent
   relays?
4. Maturity of Arduino's Zephyr core for the Opta at the time of a build decision.

## Sources

- [Arduino Opta collective datasheet (AFX00001/2/3)](https://docs.arduino.cc/resources/datasheets/AFX00001-AFX00002-AFX00003-datasheet.pdf)
- [Arduino Opta Lite, Arduino US store](https://store-usa.arduino.cc/products/opta-lite)
- [Arduino Opta WiFi, Arduino US store](https://store-usa.arduino.cc/products/opta-wifi) and [DigiKey listing](https://www.digikey.de/en/products/detail/arduino/AFX00002/17051270)
- [Opta Ext A0602, Arduino store](https://store-usa.arduino.cc/products/opta-ext-a0602) and [A0602 datasheet](https://cdn.soselectronic.com/productdata/e0/c8/7735fe8c/arduino-pro-opta-ext-a0602-afx00007.pdf)
- [ArduinoCore-mbed OPTA variant](https://github.com/arduino/ArduinoCore-mbed/tree/main/variants/OPTA): relay and ADC pin mapping
- [Opta analog input accuracy, Arduino forum](https://forum.arduino.cc/t/opta-analog-input-accuracy/1136047)
- [FAQ: Arduino Opta, Arduino Help Center](https://support.arduino.cc/hc/en-us/articles/13870453088924-FAQ-Arduino-Opta)
- [The end of Mbed marks a new beginning for Arduino](https://blog.arduino.cc/2024/07/24/the-end-of-mbed-marks-a-new-beginning-for-arduino/)
- [Arduino Zephyr core v0.3.2 adds Opta, Hackster.io](https://www.hackster.io/news/arduino-s-move-to-a-zephyr-rtos-based-firmware-makes-new-strides-with-core-v0-3-2-b29f6d909882)
- [PlatformIO: Arduino Opta board](https://docs.platformio.org/en/latest/boards/ststm32/opta.html)
- [Finder Opta user manual](https://opta.findernet.com/de/tutorial/user-manual)

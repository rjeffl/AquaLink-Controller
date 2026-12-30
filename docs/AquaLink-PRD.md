# AquaLink — Water System Controller PRD

**Version:** 0.42
**Date:** 2026-12-30
**Supersedes:** v0.41 (2026-12-28). Earlier versions are in [`archive/`](./archive/) and git history
**Status:** Draft for review
**Review record:** [`archive/AquaLink-PRD-v0.2-review.md`](./archive/AquaLink-PRD-v0.2-review.md)
**Hardware selection:** [`Hardware-selection-v0.4.md`](./Hardware-selection-v0.4.md),
[`Arduino-Opta-Lite-evaluation.md`](./Arduino-Opta-Lite-evaluation.md)
**Panel schematic:** KiCad project `AquaLink` (kept outside this repo; reference designators
below are not used in this document)
**Implementation plan:** [`Implementation-plan.md`](./Implementation-plan.md)
**MQTT and interface contract:** [`mqtt-contract.md`](./mqtt-contract.md)

> **Changes from v0.41.** The release soak passed on 2026-12-30 (BN-05), so RISK-17's bench checks are done. No requirement changes.
>
> **Changes from v0.40.** The release soak is at least 72 hours, down from 7 days (§12, RISK-17, Jeff, 2026-12-28). It counts from
> HA-09's run, which used the same image and settings. The 1 A slow-blow branch fuse is fitted. The guided away
> sequences are optional and no longer due before cutover (FR-HA3, FR-HA4).
>
> **Changes from v0.39.** Corrects the Waveshare's ADC figures (§6.2). A count is 2.61 mV, not 2.44, because full scale is
> 10.69 V. The ADC type is marked as inferred, since Waveshare doesn't publish the part. No requirement changes.
>
> **Changes from v0.38.** The panel shows the temperatures, on a page of their own (FR-UI1, Jeff, 2026-12-25). Passed on the bench the same day (FW-35).
>
> **Changes from v0.37.** What the full image showed on the bench (FW-17, HA-02, HA-03).
> - **Away** needs HA's online message retained on the broker, or the controller stays at `home` after a reconnect (FR-HA2).
> - **Gallons since the filter and lamp changes** are built (FR-HA5).
> - **The hydrant toggle** won't be used in practice, so FR-D2 is open again (HA-11).
>
> **Changes from v0.36.** What building capture and commissioning support settled (FW-17). It hasn't run on hardware yet.
> - **Capture:** the console commands, what happens when flash is full or power is cut, and what the bench data reset
>   leaves (FR-DX3, FR-C9).
> - **Commissioning:** a console command for each figure the firmware records, and how drawdown is measured (FR-C4).
> - **Pump trend:** the number of starts is a setting (FR-WP4).
> - **`filter_replaced`** starts the ΔP offset again (FR-P7).
>
> **Changes from v0.35.** What building the mains-loss shutdown and leak detection settled (FW-15, FW-16). Neither has
> run on hardware yet.
> - **Outages:** when one ends, and what an unknown DI 3, a reset or a change of the `mains` setting does (FR-PW1, FR-PW4).
> - **Recovery with a fault latched** brings UV back and keeps the valve closed. The PRD said that the fault blocks all of
>   it. The firmware has always held only the valve (FR-PW5).
> - **Recovery** in `manual` waits for a command, also when the mode changes during the shutdown (FR-PW5).
> - **Ride-through:** which outages are recorded (FR-PW6).
> - **The night leak alert** waits until an unmetered draw has lasted 5 minutes, a new setting (FR-D3). This changes a
>   requirement. While away, any draw still alerts at once.
> - **Leaks:** how an unmetered draw is confirmed (FR-D1), what the hydrant toggle does to its timer (FR-D2), and how passive
>   decay and the away test are measured (FR-D4, FR-D5).
>
> **Changes from v0.34.** What building the Droplet, pump and temperature features settled (FW-13, FW-14, FW-24, on
> FW-33's groundwork). None of it has run on hardware with real signals yet. No protective behavior changes.
> - **Droplet:** what "pressures stable" means for a qualifying sample (FR-FC2), when flow is known again after a
>   reconnect (FR-FL5), and when the "Open the ball valve" reminder ends (FR-UI4).
> - **Pump:** the CT gain is a console setting that the bench data reset keeps (FR-WP1, FR-C9). The learned
>   baseline, the trend rule, short cycling and dry running are defined (FR-WP3, FR-WP4, FR-WP7, FR-WP8), and the on
>   and off currents must be set before `pump` goes to `on` (FR-WP2). "Today" is US Eastern (FR-WP6).
> - **Temperature:** the averaging, fault and alert limits (FR-T2 to FR-T4), and the order of calibration (FR-C7).
> - **Discovery** is one message per group of entities (§8.1).
>
> **Changes from v0.33.** Corrections only, no requirement changes. The spare MIPAN is in hand (§13.1), and the
> source layout (§7.1) matches the firmware: MQTT runs in the `comms` task, and the valve and UV timing is in the
> interlock.
>
> **Changes from v0.32.** From the review of FW-31 (FW-32, FR-UV7). If flash gives an error when the latches are read,
> every latch is set. That used to read as no latch, and in `auto` the valve could open. No retry of a failed save
> comes ahead of a valve change.
>
> **Changes from v0.31.** The thermistor input circuit is settled (§6.2, D33). Each channel gains a 1 kΩ
> series resistor, so a probe lead shorted to earthed metal can't pull down the transducers' 5 V, and a
> 100 nF capacitor at the input. FR-T2 allows for the series resistor in the conversion and in the
> shorted-probe level.
>
> **Changes from v0.30.** A safety latch, or a panel clear, whose flash write failed is now tried again until it's
> saved, and `save_failed` covers it (FW-31, FR-UV7). The reset's record restores a latch after a brownout too, if it's
> still readable (FR-A8).
>
> **Changes from v0.29.** The panel lock (FW-30, [`Panel-lock-recommendation.md`](./Panel-lock-recommendation.md))
> replaces the hold that an off at the panel used to set by itself. HA, the console and the panel can each turn
> anything on or off, unless someone locks the panel. FR-A10, FR-UI4, D37 and D39 change, and an unreadable
> record of the modes now starts off and unlocked. After the review, an off, a close and the lock outlast a warm
> reset even when flash can't be written, and a failed save raises `save_failed` (FR-A8, FR-A10).
>
> **Changes from v0.28.** From building FW-28 (§9). Control can be opened with a fault latched, so UV can be turned
> off then. `auto` also offers the valve when it was closed by itself. A clear covers only what its
> screen named. A refused action says why. The status light follows the banner.
>
> **Changes from v0.27.** From building FW-27. FR-UV9 says what enforces its limit when a task stops,
> an unreadable record of the modes counts as a panel off (FR-A10), and the bench data reset forgets
> the interlock test (FR-C9).
>
> **Changes from v0.26.** The controls review is settled (FW-27, [`UI-recommendations.md`](./UI-recommendations.md)).
> - **One water-system control** for HA, the panel and the console (FR-A10, D37). Off is saved. Something
>   turned off at the panel is turned back on only at the panel, even after a power cut.
> - **Interlock test on every planned UV-off** (FR-UV9, D38), which latches a new fault if the Viqua
>   contact doesn't cut the valve's power. RISK-18 is new.
> - **`auto` once installed** (D39). The firmware default stays `manual`.
> - **More settings from HA** (D40): control mode, after-reset settings, features, spare enables and
>   log-only. FR-V9, FR-A8, FR-A9, FR-C1 and FR-C8 follow.
> - **Panel redesigned** (§9): a color overview, separate control and clear buttons, no settings.
> - **Alerts notify one by one in HA** (FR-D6), and planned changes don't notify (FR-HA11).
> - **The manual ball valve** below the motorized valve is now in §2. The away sequence closes it, then
>   turns UV off, then the valve (FR-HA3), the reverse of before.
>
> **Changes from v0.25.** FW-09 fills in what FR-P3, FR-P4, FR-P7 and FR-P9 left open: what a
> calibration point's volts mean, how long a fault takes to end, what "stable" is, when an
> auto-zero is refused, and how long a low pressure must last. The stable band, the largest
> auto-zero offset, the low-pressure hold and the frozen-reading limit are settings.
>
> **Changes from v0.24.** All firmware is built and soaked on the bench before cutover (D34),
> because every connection through Phase 2 is made that day. Phases 1A, 1B and 2 become
> activation steps (§12). New: feature settings `off`, `observe` and `on` (FR-C8), a bench data
> reset (FR-C9) and memory reporting (FR-DX7). FR-WP2, FR-PW4 and FR-P9 say what they do before
> activation. The temperature firmware and divider resistors move ahead of cutover; the probes
> can follow (D33). RISK-17 is new. USB stays reachable in the production enclosure, so the BLE
> console is dropped (D35, FR-DX6, FR-C5). The divider resistors are measured 1 % parts, and the
> CCT40-203 is confirmed solid-core. Spare relays K2–K4 and inputs DI 6–8 become usable from HA
> (D36, FR-A9, FR-DI4), and FR-A8 covers K2–K4 through a warm reset.
>
> **Changes from v0.23.** BN-08 passed: held relays stay on through warm resets on the bench, so
> FR-A8's defaults (option B) stand. RISK-16 records the evidence and what's left for cutover.
>
> **Changes from v0.22.** RISK-12 retires by design: with the valve on its own supply (D31),
> its current no longer loads the controller's 12 V. The bench brownout and fuse-trip tests are
> dropped, and BN-04 now checks the branch wiring and interlock with a switch as the Viqua
> contact. The 1 A slow-blow fuse is proven on the real valve at cutover (DP-02). §6.5 and §12
> follow.
>
> **Changes from v0.21.**
> - **New goal G9:** minimize UV lamp on/off cycles.
> - **Relay state through a warm reset is configurable (D32, FR-A8).** By default UV stays
>   powered, and the valve closes and then reopens once the interlock is validated. Two local
>   settings select this, both off (the behavior until now), or both held. FR-A4, FR-A7,
>   FR-V4, FR-V9 and FR-C5 follow; RISK-16 is new.
> - **Minimum open time (FR-V10).** The valve needs about a minute of power to charge the
>   capacitor that closes it, so planned closes wait. R-LEGACY-2 and RISK-15 record what that
>   means for an early loss of power. FR-V6 is restated as the matching minimum closed time.
> - **Water temperature (D33, §5.11):** three thermistors on Waveshare AI6–AI8, added after
>   Phase 1A. The freeze alert moves to them from the StamPLC's LM75, which reads warm.
> - §7.3 gives each FR its own paragraph.
>
> **Changes from v0.20.** BN-06 passes and retires RISK-1 and RISK-11. Every Waveshare channel
> refreshes at 25 Hz, so FR-P1 polls at 25 Hz. Two-point calibration is enough (FR-C3), and
> the unfiltered Grove 5 V stays (D22). BN-07 finds that AI4 costs the CT a
> fixed 3.4–3.5 % of its output, so firmware corrects it with a configurable gain (FR-WP1)
> and there's no op-amp follower. That retires RISK-10 and answers Q3.
> The Waveshare is now powered from PWR-485's 12 V pin on the proper 3.96 mm connector (D25
> revised), which retires RISK-14.
>
> **Changes from v0.19.** DP-01 measured the valve at 0.692 A during a normal open (a 250 ms
> maximum; the start-up peak is higher). With the rest of the controller at about 0.25 A,
> that's 94 % of the AC module's 1 A, so the valve's inrush could brown out the controller
> (RISK-12). **D31 (closed, superseding D21):** the valve branch stays on the existing 12 V,
> 2 A wall supply, which is already on the UPS. The enclosure is built and has no room for a
> DIN supply. The feed still runs in series through Viqua COM → NO → Relay 1 (FR-UV2), and
> the supply's 0 V joins the controller's at EXCON_COM. The branch fuse is 1 A slow-blow,
> half the supply's limit, so a fault opens the fuse instead of holding the supply in
> current limit. Q4 is answered for fuse sizing; RISK-12 retires after BN-04. §6.5, FR-V8,
> FR-DI1, §4.1, §6.1 and §13 follow.
>
> **Changes from v0.18.** HA-04 builds the flow-based leak detectors, log-only, and FR-HA10
> now defines them. It also corrects the reading of the 2026-11-10 night: those draws were
> normal use, not a leaking toilet flapper.
>
> **Changes from v0.17.** FW-11 builds the flash rings. FR-A2 names what an event is and the
> `event/outage` summary; FR-DX5 says which lines the log ring keeps. Both rings have a wear
> budget. The `store` task runs at 10 Hz (§7.2), and NTP corrects the RTC (§7.4).
>
> **Changes from v0.16.** FW-10 uses no Modbus library: AquaLink's own RTU codec covers
> the three function codes it needs (FC03, FC04, FC06) and runs in the host tests (§16).
> The io task sends one FC04 read a pass and collects the reply on the next, so it never
> waits on the bus (§7.2). Commissioning (§6.2) is a console command; the address stays 1.
>
> **Changes from v0.15.** BN-03 retires RISK-7. FR-DI2's margin is now measured in LED
> current, not voltage, because each input's 6.2 kΩ shunt holds the LED off until about
> 2 V at the terminal. DI 3 drops out at about 2.45 V, so a 5 V USB adapter passes with
> 6–10× margin; the 12 V inputs rest on GateLink's result (on at 5.25 V, over 3×).
>
> **Changes from v0.14.** BN-01 answers Q5 and retires RISK-9: the AC module passes
> GPIO.EXT through, so the stack is compatible, but in the panel layout the 120 V breaker
> that feeds the AC module's line in blocks the connector. GPIO.EXT is marked unavailable
> in §6.1, and the §6.4 fast path would need the breaker moved. BN-02 answers Q6 and
> retires RISK-8: the AC module's expander also holds through a CPU reset, and FR-A7's
> write opens both relays about 170–240 ms after the reset (§4.4, FR-A7).
>
> **Changes from v0.13.** §16 pins ArduinoJson 7.4.3 and records that espMqttClient's
> declared AsyncTCP dependency (LGPL-3.0) is fetched and compiled but not linked: AquaLink
> uses the synchronous client (FW-07).
>
> **Changes from v0.12.** FR-UV5 also counts lamp starts, since each power cycle shortens
> lamp life (FW-21, contract revision 6).
>
> **Changes from v0.11.** The repository goes public under the MIT license. §16 records
> the license of each pinned dependency, checked against the installed packages.
>
> **Changes from v0.10.** "UPS shed" is renamed the **mains-loss shutdown** (FR-PW4): the
> firmware's own protective shutdown when mains stays absent past the delay, meaning the
> generator didn't pick up. Being on UPS battery alone triggers nothing. MQTT values,
> the alert and the config key follow (contract revision 5).
>
> **Changes from v0.9.** Service access once the panel is mounted (plan task IF-02).
> - **No microSD card (D29).** The event log, outage buffer and high-rate captures go to
>   the `storage` partition in internal flash, and come off over WiFi. HA keeps long-term
>   history (D12).
> - **OTA is required (D11, FR-C5).** Authenticated upload, signature checked, rollback to
>   the last good image. It's never automatic, because a reboot in `manual` mode leaves
>   the house without water until someone commands it.
> - **A network console replaces the serial console (FR-DX6).** It's a password-protected
>   TCP console on the LAN, with a BLE console as the fallback when WiFi is down. The BLE
>   console is on only when a panel button turns it on, and it pairs with a passkey shown on
>   the panel. Neither console can clear a latched safety fault.
> - **USB is the last resort,** through a low-profile adapter on the installed unit.
> - **FR-C1 corrected:** calibration constants are set from the panel or console, not over
>   MQTT, as the contract already says.
>
> **Changes from v0.8.** The MQTT contract is accepted (revision 3).
> - **MQTT client is espMqttClient 1.7.3 (D30).** PubSubClient publishes at QoS 0 only.
> - **Broker access (D30):** AquaLink has its own Mosquitto user on port 1883 with no TLS,
>   and an ACL lets only HA's user publish commands to AquaLink.
> - **The contract's config ranges are frozen as v1.** Bench and site results change them
>   through a numbered contract revision.
>
> **Changes from v0.7.** From the review of the MQTT contract.
> - **Control mode (FR-V9).** Default `manual`: firmware never opens the valve or powers UV
>   by itself, matching today's manual on/off through the Zen17. Protective closes are
>   unchanged. Only the panel or serial console changes the mode.
> - **Valve state is `open`, `closed` or `fault` (FR-V3).** The valve has no position
>   feedback, so the travel-time model is gone.
> - **Pump health metrics (FR-WP3, FR-WP5, FR-WP5a):** surge peak, surge duration, steady current
>   and its deviation, each against a learned baseline.
> - **Q9 answered:** the Viqua D4+ exposes nothing beyond the dry contact.
> - **In manual mode, UV and the valve both wait for a command after a reboot or a
>   mains-loss shutdown (FR-V9, Q12 answered).**
> - **Guided away shutdown and return move to HA (FR-HA3, FR-HA4, Q11 answered).** HA
>   scripts run them through the ordinary UV and valve commands. Firmware keeps `auto`
>   mode, UV restore included, but it's off in `manual`.
> - **Once mounted, the StamPLC's microSD slot and USB port can't be reached** (the AC
>   module covers the slot; the back panel hides USB). New open decision D29: fit a
>   permanent card or none. OTA (D11) and the serial-console functions need answers too,
>   before the panel is assembled (plan task IF-02).
> - **Firmware's scope is time-critical and safety functions** (§4.2). Sequences and
>   convenience automation go to HA.
>
> **Changes from v0.6.** The MQTT contract (IF-01) is written, and §8.1 follows it.
> - **Discovery goes to `homeassistant/device/<device_id>/config`**, one device-based
>   message. HA reads Discovery only under its own prefix, so v0.6's `config/...` under the
>   AquaLink base would never have been found.
> - **New topics:** `event/command` reports every command's result (FR-A5), `state/config`
>   shows the runtime configuration (FR-C1), and `diag/raw` is FR-DX2's gated topic.
> - **`cmd/away` is a retained JSON message that HA republishes every 10 minutes.** It's stale
>   after 30 minutes or while HA is offline (FR-HA2).
> - **`device_id` is a configured name**, default `aqualink`, not derived from the MAC.
>
> **Changes from v0.5.** Phasing puts the valve first (D28).
> - **Phase 1 splits in two.** Phase 1A moves the valve, Viqua control and the Hawkeye H800
>   pump switch to AquaLink, and removes the Zen17, the Z-Wave switch and the Mimo2+
>   together to make room for the enclosure. P1 and P2 are rewired then, but pressure
>   firmware comes up in Phase 1B. The valve is the only safety-critical function; the gap
>   in low-pressure alerting between 1A and 1B is accepted (§12).
> - **Parts are in hand** except the CCT40-203 and a spare MIPAN, both on order. The spare
>   MIPAN lets every §6.2 step run on the bench. The installed MIPANs, valve, Viqua and
>   Droplet stay in place, and valve current (Q4) is measured on the existing installation.
>
> **Changes from v0.4.** Reconciled with the panel schematic.
> - **The valve relay is Relay 1**, on its NO contact (D26). Relay 2 is now the spare.
>   R-LEGACY-3, FR-UV2, FR-UV6, FR-V1, FR-V7 and §6 are renumbered to match.
> - **The 12 V tap is the StamPLC's 3-pin DC power terminal**, not the PWR-485 power pins
>   (D25). PWR-485 carries RS485 signals only. The Waveshare feed is unfused by decision
>   (§6.5, RISK-13).
> - **Valve-branch fuse set at 750 mA slow-blow** (D21). The legacy pump current switch on
>   DI 4 now runs from the fused branch.
> - **Mains sense comes from the generator-backed receptacle beside the UPS** (D27,
>   FR-PW1), with a 5 V USB or 12 V adapter. FR-DI2 gains a 5 V dropout criterion.
> - **No RC filter on the Grove 5 V by default** (D22 revised). Bench step 6 uses the
>   Waveshare itself to decide whether one is needed.
> - New risks RISK-13 and RISK-14.
>
> v0.4's change list is in git history (commit 88df13a).

---

## 1. Overview

### 1.1 Summary

AquaLink is an ESP32-based controller that consolidates monitoring and control of the household
well water system: well pump activity, cartridge filtration, UV disinfection, and the downstream
shutoff valve. It replaces a Z-Wave switch, a Zooz Zen17, a Mimo2+, and the Indigo scripts that
tie them together with one purpose-built device that runs its safety logic locally and publishes
state to Home Assistant over MQTT.

**WellLink** is now defined in the LoRa-RAN project: LRAN node `0x02`, a well-level monitor
about 100 m from the house. AquaLink and WellLink are separate projects. Where both are
deployed, HA correlates their data (§3.3).

### 1.2 Goals

| # | Goal |
|---|------|
| G1 | Consolidate water-system I/O onto one controller, retiring the Zen17, Z-Wave switch, and Mimo2+ |
| G2 | Run all safety-critical logic locally; degrade gracefully without HA, MQTT, or Wi-Fi |
| G3 | Sample pressure fast enough to characterize pump cycles, drawdown, and filter ΔP |
| G4 | Derive a defensible filter-fouling metric based on time and flow-normalized ΔP |
| G5 | Monitor real pump current, with enough time resolution to see start-transient behavior |
| G6 | Detect pump, tank, and leak faults that are currently invisible |
| G7 | **Remove this subsystem's dependency on Indigo**, which is being retired |
| G8 | Preserve and strengthen the fail-safe behavior of the UV interlock |
| G9 | Minimize UV lamp on/off cycles, since each one shortens lamp life. G8 takes priority where they conflict |

### 1.3 Non-goals (v1)

- Replacing the mechanical pressure switch or switching the well pump.
- Water quality sensing.
- Automated response to leak conditions beyond alerting (see §5.9).
- Battery-backed operation beyond the existing UPS.
- Flow measurement in firmware (see §4.2).

---

## 2. Existing system (as-is)

### 2.1 Water path

```
                  ┌── yard hydrant (unfiltered, no metering)
                  │
Well pump ────────┤
 (3-wire sub,     │
  control box     └── pressure tank tee ──┬── drain valve
  at well)             WX-202, 20 gal     │
                       precharge 38 psi   │
                                          ▼
                                        [P1]
                                          │
                                   Pentek DGD-2501-20  (sediment)
                                          │
                                   3" SS nipple  (no tap available)
                                          │
                                   Pentek EPM-20BB   (carbon block)
                                          │
                                        [P2]
                                          │
                                    Viqua D4+ UV
                                          │
                                   Motorized valve (MSV00039)
                                          │
                                   Manual ball valve
                                          │
                                  13" vertical 3/4" PEX ── [Droplet]
                                          │
                                        House
```

Pump control is by a Square D Pumptrol 9013FSG2M4 pressure switch set 40/60, with a 10 psi
low-pressure cutoff that latches out and requires manual reset.

### 2.2 Components

| Component | Detail |
|---|---|
| Well pump | **3-wire submersible** (confirmed 2026-11-14), 3/4–1 hp, 240 V split phase, 20 A 2-pole breaker, control/start box at well. Backflow is held by the pump's **check valve** |
| Pressure switch | Square D Pumptrol 9013FSG2M4, set 40/60, 10 psi low-pressure cutoff (manual reset) |
| Pressure tank | Amtrol WellXTrol WX-202, 20 gal nominal, 38 psi precharge |
| Yard hydrant | Unfiltered branch between pump and tank |
| Drain valve | At the pressure tank tee |
| Filter 1 | Pentek DGD-2501-20, dual-gradient sediment, 20" BB |
| Filter 2 | Pentek EPM-20BB, carbon block, 20" BB |
| Inter-filter | 3" stainless nipple — no pressure tap possible |
| UV | Viqua D4+, dry contact with NO / COM / NC (manual 520351-R RevD §4.6). **The relay is unenergized when the unit is unpowered, warming up, or reporting low UV or any other fault**, so NC is closed and NO is open in every not-ready state (confirmed 2026-11-14) |
| P1 | Honeywell MIPAN2XX100PSAAX, pre-filter, 0.5–4.5 V ratiometric, 0–100 psi |
| P2 | Honeywell MIPAN2XX100PSAAX, post-filter / pre-UV, same |
| Transducer supply | Dedicated 5 V supply. **Retired in v0.4**: the transducers move to the StamPLC's 5 V (§6.5) |
| Valve | U.S. Solid MSV00039, 12 V open / 0 V closed, ~5 W |
| Manual ball valve | Immediately downstream of the motorized valve (Jeff, 2026-12-22). Closed by hand before a long shutdown. Not sensed |
| Valve supply | Existing 12 V supply. **Retired in v0.4**: the valve moved to a fused branch of the controller 12 V (D21). **v0.20 keeps it** (D31, §6.5): the existing 12 V, 2 A wall supply, on the UPS, still feeds the valve through the Viqua contact |
| Flow | **Droplet (installed).** Clamp-on ultrasonic on the 13" vertical PEX span. MQTT device `droplet-49B0`. Pipe detection and a 1-gal flow calibration were run around 2026-11-10 |
| UPS | Liebert PST5, 350 VA, on a generator-backed circuit |
| Generator | Whole-home standby; starts, warms, and transfers critical circuits in 15–30 s |
| Observed filter life | ~6 months in practice |
| Observed pump output | ≤ ~5 gpm; tank buffers short high-demand draws. Droplet has recorded peaks of 5.45 gpm on tank draw |

### 2.3 What gets retired

The Z-Wave switch and Zooz Zen17 are repurposed elsewhere. The Mimo2+ ADC sampling of P1/P2 is
retired. The Indigo scripts for this subsystem are disabled at the Phase 1A cutover and go
away with Indigo. The pump current switch (a Hawkeye H800, wired to the Zen17 today) moves to
a spare DI for commissioning cross-validation, then is freed.

### 2.4 Behavior to preserve

**R-LEGACY-1.** The UV interlock remains a *hardware* series interlock. The Viqua dry contact
stays physically in series with the valve's 12 V feed, so the valve cannot be held open by
firmware when the UV is not ready. Firmware may close the valve; it may never override the lamp
interlock.

**R-LEGACY-2.** Loss of controller power results in a closed valve (inherent — the valve closes
when 12 V is removed). The valve closes on a capacitor that takes about a minute to charge, so
this holds only once it has been powered that long (FR-V10, RISK-15).

**R-LEGACY-3.** "Relay 1 energized (valve open commanded) but no 12 V sensed at the valve"
remains a detected and reported fault. With independent UV sensing (§5.4) this condition
becomes unambiguous: it now means a *valve circuit* fault specifically, rather than an
unresolved mix of UV and wiring causes.

---

## 3. Scope

### 3.1 In scope — AquaLink firmware

Viqua AC power control; valve 12 V control and valve-power sense; independent Viqua dry-contact
sense with plausibility checking; high-rate dual pressure acquisition and derived pressure
metrics; water and pipe temperature; pump current monitoring and cycle analytics; pressure-decay leak detection;
low-pressure-cutoff warning; mains-present sense and UPS ride-through behavior; local control
logic with autonomous fail-safe; local display, buttons, and physical fault clear; MQTT with HA
Discovery; direct subscription to Droplet's MQTT topics.

### 3.2 In scope — Home Assistant (mc-home-assistant)

Flow and volume accumulation from Droplet; filter fouling model and service-life tracking;
consumption trending; flow-based leak detection; tank drawdown trending; **home/away master
state**; yard hydrant toggle; notifications; dashboards; long-term history. The HA side lives
in the `mc-home-assistant` repository as a package (§8.3).

### 3.3 Deferred / future

Fast pump-current path for transient detail (§6.4, Phase 3 option); pump energy and
power-factor logging (§6.4 option B); leak-sensor inputs on spare DIs; UPS battery telemetry
via NUT; second-stage or point-of-use filter monitoring; **correlation with WellLink well
level** in HA, for dry-run, low-pressure and drawdown analysis; HVAC and other roadmap
projects.

---

## 4. Architecture

### 4.1 Topology

```
  ┌──────────────── AquaLink (StamPLC / ESP32-S3) ──────────────────┐
  │                                                                 │
  │  StamPLC AC module                                              │
  │    AC in ◄──────────────── UPS outlet                           │
  │    12 V out ─► StamPLC 12 V bus ─► PWR-485 ─► Waveshare power   │
  │  Valve 12 V PSU (UPS) ─► 1 A fuse ─► valve branch (Viqua COM)   │
  │    AC relay (NO) ────────► Viqua AC power                       │
  │                                                                 │
  │  Relay 1 (NO) ─────────────► Valve 12 V (in series w/ Viqua NO) │
  │  DI 1    ◄────────────────── 12 V present at valve              │
  │  DI 2    ◄────────────────── Viqua NC ("UV not ready")          │
  │  DI 3    ◄────────────────── Mains present (generator, non-UPS) │
  │  DI 4    ◄────────────────── Legacy pump current switch (temp)  │
  │  DI 5    ◄────────────────── Valve branch present (after fuse)  │
  │                                                                 │
  │  Grove 5 V ─────────────────► P1, P2 supply; AI3 rail ref       │
  │                                                                 │
  │  PWR-485 (A/B, 12 V) ◄──► Waveshare Analog Input 8CH (B)        │
  │                 AI1  P1               (0–10 V, differential)    │
  │                 AI2  P2               (0–10 V, differential)    │
  │                 AI3  5 V rail ref     (0–10 V)                  │
  │                 AI4  Pump current     (0–10 V, CCT40-203)       │
  │                                                                 │
  │  Display / 3 buttons ─────► local status + physical fault clear │
  └──────────────────────────┬──────────────────────────────────────┘
                             │ Wi-Fi / MQTT
                             ▼
     Droplet ──────► Mosquitto broker (mc-home-assistant)
  (droplet-49B0)             │
                             ▼
                   ┌─── Home Assistant ────┐
                   │  Home/away (master)   │
                   │  Volume meters        │
                   │  Filter model         │
                   │  Consumption trends   │
                   │  Drawdown trending    │
                   │  Notifications        │
                   └───────────────────────┘
```

### 4.2 Division of responsibility

The split follows a single rule: **anything protective lives in firmware and needs no network;
anything analytical lives in HA and may.**

| Domain | Owner | Consequence of loss |
|---|---|---|
| UV interlock, valve fail-safe, latched faults | Firmware | None — hardware interlock persists |
| Pressure acquisition and decay detection | Firmware | None |
| Pump current, cycle detection, dry-run alarms | Firmware | None |
| Mains sense and mains-loss shutdown | Firmware | None |
| Flow rate and volume | Droplet → MQTT | Analytics pause; unmetered-draw state goes unknown; no safety impact |
| Filter fouling model and service life | HA | Trend gap; no safety impact |
| Consumption trending, drawdown history | HA | Trend gap |
| Home/away state | HA → MQTT | Firmware falls back to "home" (conservative) |

**Firmware does what HA can't do adequately:** anything time-critical or safety-related.
Sequences and convenience automation, such as the guided away shutdown and return
(FR-HA3, FR-HA4) or a scheduled startup, belong in HA, using the same UV and valve commands
a person would. Firmware still enforces the interlock and latches on every such command. The water-system
control and its interlock test (FR-A10, FR-UV9) are in firmware, because the test has to act before HA could react.

The Droplet dependency is acceptable because it sits entirely on the analytical side. If
Droplet, HA, or the network fails, the water system keeps operating safely, and only the
reporting degrades.

### 4.3 Control authority model

1. **Hardware interlock** — Viqua contact in series with valve power. Not overridable.
2. **Local firmware logic** — protective actions, safe defaults, latched faults. Network-independent.
3. **Home Assistant** — presentation, analytics, long-horizon automation, notifications. Advisory
   only. Loss of HA must not change the physical state of the system.

### 4.4 Platform

**M5Stack StamPLC** (K141; **ESP32-S3FN8, 8 MB flash, no PSRAM**): 8 opto-isolated DI at
5–36 V, 4 relays rated 5 A at 250 VAC / 28 VDC, PWR-485 and PWR-CAN, 2× Grove, GPIO.EXT,
1.14" 135×240 display, 3 user buttons, buzzer, microSD, RTC, onboard LM75 and INA226,
6–36 V DC input, DIN rail mount.

**M5Stack StamPLC AC** (A160): 100–240 VAC in, isolated 12 V / 1 A (12 W) out to the
StamPLC. It also has one NO relay rated 10 A at 240 VAC (HF3FF/005-1HTF), driven by a
PI4IOE5V6408 expander at I²C 0x44, pin P2 (`REL_EN`). It connects through the StamPLC-Bus
header and mounts on DIN rail. The two assemble as one unit with the bus connector inside, so
the panel design treats them as a single module.

Known constraints that shape the design:

- **No native analog inputs.** The DI channels are opto-isolated digital only, so analog
  acquisition goes to the Waveshare (§6.2).
- **DI and relays sit behind I²C expanders** (AW9523B, and the AC module's PI4IOE5V6408).
  Inputs are polled, not interrupt-driven. That's acceptable for slow states.
- **A CPU reset resets neither relay expander.** A software, panic or watchdog reset leaves
  the AW9523B's relays and the AC module's `REL_EN` where they were until firmware writes
  the latch (GateLink R-3.5j; BN-02). FR-A7 covers this. FR-A8 uses it to keep UV powered. A chip reset (power-on, brownout,
  USB) holds both expanders in reset through GPIO 3, which turns their relays off.
- **The inputs have thin margin at 12 V.** The EL3H4 gets about 1.76 mA of LED current at
  12 V, and a worst-case part can read below logic high (§6.6).
- **The INA226 reads VIN only.** Its shunt is on the host's 5 V output, not the controller's
  supply (GateLink measurement M12).
- **No PSRAM.** High-rate capture buffers live in internal SRAM and go to the flash
  `storage` partition (D29).

### 4.5 Firmware approach

Custom C++ (Arduino on ESP-IDF via PlatformIO), acting as its own MQTT client with HA
Discovery. ESPHome was considered and set aside: the stateful interlock and fault-latching
logic is awkward in YAML, and StamPLC would need custom components regardless.

**Baseline: GateLink's StamPLC board layer**, copied from `LoRa-RAN/firmware/gatelink`
(`board_stamplc.*`, MIT, same author) and free to diverge from there. AquaLink isn't part of
the LRAN fleet and takes no dependency on that repository (D18). The copy brings:

- Relays and inputs over the AW9523B, the buttons, buzzer, INA226, LM75, RTC, LCD, and
  microSD behind a SPI lock. AquaLink fits no card (D29), so the SD code stays unused.
- The early relay-off write at boot.
- The rule that one task owns the internal I²C bus.
- The host-test seam: Arduino-free modules build under `env:native`.

The toolchain is pinned to versions GateLink has run on this board: `espressif32@6.13.0`,
`m5stack/M5StamPLC@1.2.0`, `m5stack/M5Unified@0.2.20`, `m5stack/M5GFX@0.2.27`. Required
build flag: `ARDUINO_USB_CDC_ON_BOOT=1`, because the StamPLC has no USB-UART bridge.

New for AquaLink: a driver for the AC module's relay expander, a Modbus RTU master, and
Droplet subscription.

---

## 5. Functional requirements — firmware

### 5.1 Pressure acquisition

**FR-P1.** Acquire every Waveshare channel in a single FC04 read of `3x0000–0007`, polled at
25 Hz, which every channel keeps up with (BN-06). Only a sample whose
value has changed counts as new, and it is timestamped when it arrives. Pressure statistics
need at least 10 Hz of fresh samples.

**FR-P2.** The MIPAN2XX transducers are ratiometric to their 5 V supply. AI3 monitors that
rail, and every conversion uses the measured rail rather than an assumed 5.000 V. P1, P2 and
the rail go through the same ADC and reference (inferred, §6.2), so the ratio
cancels ADC reference drift as well as supply drift.

**FR-P3.** Convert using `psi = 100 × (Vout/Vsupply − 0.10) / 0.80`, with per-channel offset and
span calibration constants in NVS. A calibration point's volts are the output scaled to a
5.000 V supply (`5 × Vout/Vsupply`), so a point doesn't depend on the rail that day. An
uncalibrated channel uses this nominal transfer and is marked uncalibrated.

**FR-P4.** Flag sensor faults on `Vout/Vsupply < 0.05` (open or short to ground) or `> 0.95`
(short to supply) sustained beyond 1 s; mark that channel invalid. Mark both channels invalid
when the rail reading is outside 4.5–5.5 V, or when the Modbus read fails for longer than 1 s.
A module that answers with every channel unchanged for a configurable time (default 10 s)
counts as a failed read. A sensor
reading outside its limits is left out of the statistics at once, so a failing wire can't look like
low pressure. A fault ends after 1 s without it.

**FR-P5.** Maintain rolling per-channel statistics over a configurable window (default 10 s):
instantaneous, mean, min, max, and slope in psi/s.

**FR-P6.** Compute **ΔP = P1 − P2** per sample plus its rolling mean.

**FR-P7. Zero-flow auto-zero.** When pressures have been stable for a configurable dwell
(default 60 s), true ΔP across the housings is ≈ 0, provided there's no draw in progress.
"No draw" means the pump isn't running, and Droplet is fresh and below its zero-flow deadband
(FR-FL4). Record the measured ΔP as a *differential offset* and subtract it from then on. Keep
a rolling median of the last N auto-zero events (default 20) rather than trusting a single
sample. Publish the current offset, because drift in it is itself a sensor-aging diagnostic.
If Droplet is stale, require pressure stability alone over a longer dwell (default 180 s).
- **Stable** means neither P1 nor P2 has moved by more than a configurable band (default 0.5 psi,
  which is 4× the noise BN-06 measured).
- Each quiet period gives one event, from the mean ΔP over it. The pump must be known to be off.
- A ΔP beyond a configurable limit (default ±5 psi), or a system below `lp_alarm_psi`, is
  refused: that's a housing isolated or drained for a filter change, not sensor offset.
- The history survives a restart. A calibration change clears it, and so does HA's `filter_replaced`. ΔP is then uncorrected
  until the next quiet period.

> Each transducer is ±1–2 % FS, or ±1–2 psi, which is the same order as the ΔP being trended.
> Offset cancellation is what makes the filter model viable at all.

**FR-P8.** Publish at reduced rate: 1 Hz while a draw is in progress, otherwise on-change with a
0.5 psi deadband and a 60 s heartbeat.

**FR-P9. Low-pressure cutoff warning.** The 9013FSG2M4 latches out below 10 psi and requires
manual reset at the switch. Publish a **warning** when P1 falls below a configurable threshold
(default 15 psi) and a **latched alarm** when P1 falls below 12 psi, on the reasoning that
advance notice is worth far more than after-the-fact notification. Detect the tripped state as
P1 below cutoff with no pump current for longer than a debounce (default 60 s). Until the
`pump` feature is `on` (FR-C8), "no pump current" comes from DI 4. A level must hold for a configurable time
(default 1 s), and ends 1 psi above its threshold. The latch is the alert, which stays listed until it's acknowledged.
While P1 is invalid the level is unknown and its alerts stay as they were.

**FR-P10. System curve capture.** Log paired (draw magnitude, pressure sag) observations so the
relationship between household usage and pressure loss at specific fixtures can be characterized
over time. Reporting is in HA (§5.10); firmware only supplies timestamped pressure at rate.

### 5.2 Flow

**FR-FL1.** Droplet supplies flow and volume. It publishes directly to the Mosquitto broker
(measured 2026-11-14):

| Topic | Payload | Cadence | Retained |
|---|---|---|---|
| `droplet-49B0/state` | `{"server","signal","volume","flow"}` | About 5 s while water flows, 30 s when idle | No |
| `droplet-49B0/leak` | `{"high_leak","low_leak"}` as `ON`/`OFF` | About 60 s | No |
| `droplet-49B0/health` | `online` | About 1 s | No |

`flow` is an instantaneous point sample in L/min. `volume` is the mL delivered since the
previous `state` message. AquaLink firmware does not measure flow. The device ID `49B0` is
configuration, not code.

**FR-FL2.** The firmware subscribes to `state` and `health` directly. It uses them for
annotation, for the auto-zero gate (FR-P7), and for the unmetered-draw state (FR-D1). No
protective behavior depends on them.

**FR-FL3. Derived flow.** Treat flow over an interval as `volume ÷ the time since the
previous message`, not as the `flow` field. One measured sample reported `flow` 4.91 L/min,
and the next reported 0.00, while 958 mL had been delivered across those 15 s.

**FR-FL4. Zero-flow deadband.** Idle messages carry noise of about ±15 mL (1σ) per 30 s, and
some deltas are negative (measured 2026-11-03 to 11-14). Treat derived flow below a
configurable deadband as zero. The default is 0.05 gpm, to be set from a night of idle data.

**FR-FL5. Staleness.** Droplet data is *fresh* while `health` has arrived within 5 s and a
`state` message within 45 s. Otherwise flow is `unknown`, and the logic that depends on it
falls back as each requirement states. Nothing is retained, and FR-FL3 needs the time between two
messages, so flow is also unknown after a reconnect until the second `state` message arrives.

**FR-FL6.** Cumulative totals are accumulated in HA (§5.10), not in firmware NVS.

**FR-FL7.** Droplet sits downstream of the valve on the 13" vertical PEX span, with no live
branches between the filters and that point. Metered flow therefore equals filter flow exactly.
The yard hydrant, being upstream of the tank, is unmetered by design (§5.8).

### 5.3 Filter condition

Filter analytics run in Home Assistant (§5.10). Firmware supplies the pressure side.

**FR-FC1.** Firmware publishes ΔP, the differential offset, and per-channel validity at the
rates in FR-P8. Firmware also publishes the **mean ΔP over each Droplet message interval**,
keyed to that message's timestamp, so HA can pair ΔP with derived flow (FR-FL3) over the
same window.

**FR-FC2.** Firmware publishes a qualifying-sample flag. It's true when derived flow over
the interval is above a minimum (default 1 gpm), pressures are stable, and Droplet is
fresh. A true flag means the sample is usable for curve fitting. "Stable" here isn't FR-P7's: a draw
moves the tank several psi a minute, so that test is rarely met during one. It means that at every logic tick of
the interval P1 and P2 each change by 0.5 psi/s or less, and ΔP by 0.1 psi/s or less.

### 5.4 UV system control

**FR-UV1.** Control Viqua AC power with the **StamPLC AC module's relay**. That keeps mains off
the StamPLC's own relay terminals.

**FR-UV2. Interlock wiring order.** The 12 V feed goes **first** to the Viqua COM; NO feeds the
AquaLink valve relay, which feeds the valve; NC feeds DI 2.

```
Valve 12 V ──► Viqua COM ──┬── NO ──► AquaLink Relay 1 ──► Valve
                           └── NC ──► DI 2  ("UV not ready")
```

This preserves the series interlock exactly — both contacts must still be closed for the valve to
open — while keeping the NC sense live regardless of the AquaLink relay's state. The reverse order
would leave NC dead whenever AquaLink had commanded the valve shut, falsely reporting "UV ready."
NC drives only a DI optocoupler at a few mA, so Viqua contact ratings are not a concern on that
leg.

The Viqua relay de-energizes when the unit is unpowered, warming up, or reporting a fault, so
**DI 2 is active in every not-ready state** (§2.2).

**FR-UV3. Warm-up.** After commanding UV power on, the valve shall not open until the Viqua
reports ready via DI 2, subject to a maximum warm-up timeout (default 300 s). Reaching the timeout
without a ready indication is a fault per FR-UV6.

**FR-UV4.** Enforce minimum UV on-time and off-time (defaults 15 min and 5 min) to prevent
lamp-life-shortening cycling from automation churn.

**FR-UV5.** Track UV lamp hours, lamp starts and days since replacement; warn at 11 months, alarm
at 12 months or the manufacturer interval. Provide a "lamp replaced" reset.

**FR-UV6. Latched UV fault.** This is the central safety behavior of the system.

*Fault condition:* UV power is commanded **on**, the warm-up window has elapsed, and DI 2
indicates not-ready.

*Response:* de-energize Relay 1 immediately, latch the fault, raise an alert, and **hold the valve
closed until a human clears it**.

*Exclusions:* no fault is raised when UV power is commanded off (a not-ready indication is
expected), nor during the warm-up window (state is `warming`, not `fault`).

*Clearing:* the latch clears **only by physical button press on the AquaLink panel**. It is not
clearable over MQTT, from HA, or from the phone app.

> Rationale, recorded deliberately: a Viqua error outside a power transition means a lamp or
> controller problem that requires reading the Viqua's own LCD to diagnose. Requiring physical
> presence guarantees someone has stood in front of the unit. **The accepted consequence is that a
> transient lamp-low event at 2 AM leaves the house without water until someone walks to the
> panel.** This is a deliberate trade of availability for potable-water safety, and it is a change
> from the current system, which would silently self-recover.

**FR-UV7.** Latched-fault state must survive reboot. On boot with a stored latch, the valve stays
closed and the fault remains displayed.
- **If flash can't be written,** the latch still holds, and firmware tries again after 5 s, then at longer intervals up
  to 5 min, and at once with each new latch or clear. It tries a last time before a planned restart. After three failed
  writes in a row, about 15 s, `save_failed` is raised until one succeeds. FR-A8's record also keeps the latch through a
  warm reset. Only a power cut before a write succeeds can lose it.
- **If flash can't be read at boot,** or the record is damaged, every latch is set, with its raised time unknown. After a
  read error that is saved too, so a later boot that can read flash doesn't undo it. Only "no such record" counts as no
  latch, as on a new unit.
- **A panel clear is saved the same way.** Until a write succeeds, any reset brings the fault back, and it needs another
  clear at the panel. That's deliberate: a fault that comes back is safer than one that's lost.
- **A retry changes no latch.** It only writes what's in force. It waits while an interlock test runs, and while a valve
  change hasn't reached the relay yet. The first write of a new latch doesn't wait.

**FR-UV8. UV sense plausibility.** With UV power off, the Viqua relay is unenergized, so NC
is closed and DI 2 must read not-ready. **If DI 2 reads ready while UV power has been off for
longer than a settling time (default 5 s), raise a latched UV-sense fault.** The likely
causes are an open NC wire, a failed opto input, or a lost common. The response is the same
as FR-UV6: the valve is held closed, and only the panel can clear the fault. The check runs at
every UV-off interval, including boot (before UV power-on) and away shutdown, so a broken
sense path can't sit undetected behind a "ready" reading.

> The series interlock still protects the house when DI 2 fails. FR-UV8 exists so that
> FR-UV6's fault detection can't fail silently.

**FR-UV9. Interlock test (D38).** A planned UV-off proves that the Viqua contact cuts the valve's
power by itself. It runs whenever a command turns UV off (FR-A10, or UV alone) while the valve is
powered open, UV is ready and no fault is latched:

1. Wait out FR-UV4's minimum on-time and FR-V10's minimum open time, as for any planned UV-off.
2. Turn UV power off and **keep Relay 1 energized**. This is the one case where firmware doesn't
   open Relay 1 as soon as UV isn't ready.
3. **Pass:** DI 1 loses 12 V and DI 2 reads not-ready, with DI 5 still live. Open Relay 1.
4. **Fail:** DI 1 still has 12 V at the limit, `interlock_test_s` (default and maximum 10 s). Open Relay 1
   and latch an **interlock fault**: valve held closed, cleared only at the panel, like FR-UV6.
5. **Inconclusive:** the branch dies (DI 5), or anything in the next rule ends the test. Open Relay 1.

- **Anything protective ends the test at once** and opens Relay 1: a latch, a mains-loss shutdown, an
  immediate panel off (FR-UI4) or any reset. If DI 2 stays at "ready", FR-UV8 latches at its settling
  time, usually before the limit.
- **It never runs for a fault, a mains loss, a restart or a valve-only close.**
- **The limit holds if a task stops.** The logic task ends the test on its last tick inside the limit. If
  it's late, the relay task opens Relay 1 at the limit. If that task hangs or can't write the relay, the
  controller restarts just before the limit, which opens it.
- The latest result, its time and how long the contact took are saved and published. A failure always alerts.

> R-LEGACY-1 still holds: the Viqua contact stays in series, and the test shows that it works. The accepted
> exposure is up to 10 s of water past an unlit lamp if that contact is stuck. Closing the manual ball valve
> first removes it, and every off prompt says so. Firmware can't sense that valve and never assumes it's closed.

### 5.5 Valve control

**FR-V1.** Control the valve's 12 V feed via Relay 1's **NO** contact, downstream of the Viqua
NO contact. A de-energized relay must mean a closed valve (FR-V4, FR-UV6).

**FR-V2.** Sense 12 V presence at the valve on DI 1.

**FR-V3.** Model valve state as `open`, `closed` or `fault`, from Relay 1 and the 12 V
sense. The valve has no position feedback and reports no travel, so `open` means powered
open.

**FR-V4.** Default on boot is **closed**, pending UV-ready and interlock validation. Never restore
an open valve without revalidating. The one exception is a warm reset with `valve_reset` set
to `hold` (FR-A8), where the valve stays open while validation runs against a 10 s limit.

**FR-V5.** Commanded modes: `auto`, `force_closed`, `open_request`. There is no force-open —
opening always requires the interlock. In `manual` control mode (FR-V9) `auto` isn't
available and `open_request` is one-shot.

**FR-V6. Minimum closed time.** Once the valve loses power, don't repower it until a
configurable dwell has passed (`valve_dwell_s`, default 30 s, range 10–600 s), so that it
finishes closing first. U.S. Solid gives 6–8 s of travel. The dwell runs from any close, for any
reason, and from boot. It delays only opening, never a close.

**FR-V7. Valve circuit fault.** It's a valve circuit fault when Relay 1 is **energized (valve
open commanded)**, DI 2 shows UV ready, and DI 1 has shown no 12 V for longer than a debounce
(default 5 s). The fault latches, is distinct from the UV fault, and can be cleared from the
panel.

**FR-V8. Valve-branch loss.** The valve and the Viqua COM are fed from the valve supply
through the valve-branch fuse (§6.5, D31). While the controller runs, the branch can be lost
to a blown fuse or to the valve supply failing. DI 5 senses the branch downstream of the fuse and ahead of the Viqua
COM.

- **DI 5 dead:** raise a latched valve-branch fault. Suppress FR-V7 and FR-UV8, whose
  symptoms it explains: DI 1 and DI 2 are both dead, so DI 2 reads "ready".
- **DI 5 live:** FR-V7 and FR-UV8 apply unchanged. An open NC wire is no longer ambiguous
  with supply loss.

Either way the valve has no power and is closed, so the outcome is fail-safe.

**FR-V9. Control mode.** A persisted setting, `manual` (default) or `auto`, decides whether
firmware may turn UV on or open the valve by itself.
- **`manual`:** UV powers on and the valve opens only on an explicit command from HA or the
  panel, the valve through the interlock. After any close (command, latch, mains-loss or
  panel shutdown, reboot) the valve stays closed until the next open command. Likewise, after a
  reboot or the end of a mains-loss shutdown, UV stays off until commanded on. The accepted cost is
  that such a reset leaves the house without water until someone acts. **A warm reset is the
  exception:** with FR-A8's default settings, UV power and an open request that were in force
  before it carry on after it. That resumes a person's command; it isn't a new one.
- **`auto`:** firmware opens the valve whenever the interlock allows, and restores UV after
  a reboot or a mains-loss shutdown. It's kept and built, but off while the mode is `manual`.
- **Protective actions are the same in both.** The mode governs only the step back on.
- The mode is changed from HA or the service console, confirm-guarded (FR-C1). Contract §4.0 has the
  detail. **The installed system runs in `auto`** (D39), set at cutover; `manual` is for service and testing.

**FR-V10. Minimum open time.** The MSV00039 is a 2-wire auto-return valve: it closes on an
internal capacitor, charged while the valve is powered. U.S. Solid says to power it for
"approximately one minute" for it to close when power is removed
([product page](https://ussolid.com/products/motorized-ball-valve-3-4-stainless-steel-ball-valve-with-manual-function-full-port-9-24v-ac-dc-and-2-wire-auto-return-setup-by-u-s-solid-html),
read 2026-12-19). Once opened, keep the valve powered for a configurable minimum
(`valve_min_open_s`, default 60 s, range 60–600 s), timed from when DI 1 first shows 12 V.
- **Planned closes wait.** A close command, a UV-off command (which would drop the valve's
  12 V at the Viqua contact), a console reboot or an OTA restart is deferred until the minimum
  has passed, and the time left is reported.
- **Protective closes never wait.** A latch, UV not ready (except during FR-UV9's test), a mains-loss
  shutdown or an immediate panel off (FR-UI4) de-energizes Relay 1 at once. Firmware never delays one to charge the capacitor.
- **An early close is reported.** If the valve loses power before the minimum for any reason,
  raise a warning that it may not have closed fully, naming the manual ball valve as the
  backup. The valve has no position feedback, so firmware can't confirm it. This includes an
  unplanned controller reset, so the open time must be recoverable at the next boot.

FR-V6's minimum closed time is the counterpart: it delays the next open, not a close.

### 5.6 Well pump monitoring

Priority is **pump and control-box condition over energy accounting.** The 3-wire submersible's
control box contains a start capacitor and start relay, and those are the wear items. Their
degradation appears as a stretched or repeated start-current transient lasting a few hundred
milliseconds — invisible to a 1 Hz energy meter. Time resolution therefore outranks measurement
richness.

**FR-WP1.** Monitor pump current with a self-powered CT transducer with a 0–10 V output
(Dwyer CCT40-203, §6.4) on Waveshare AI4, sampled with the other channels (FR-P1). **The transducer's response
time shall be 250 ms or faster** (§6.4). Scale AI4 with a configurable gain, default 0.473 V
per amp on the 20 A range instead of the nominal 0.5, because the Waveshare's input loads the
CT's output (BN-07). Check it against a clamp meter after replacing the CT or the Waveshare. The gain is
set from the service console (0.30 to 0.70 V per amp). A change drops the cycle in progress and rescales the
learned currents. After a new CT, reset both pump baselines too.

**FR-WP2.** Derive pump on/off from a current threshold with hysteresis and debounce, replacing
the legacy current switch. Retain the switch on DI 4 through commissioning for cross-validation.
DI 4 stays the source until the `pump` feature is `on` (FR-C8). The on and off currents have no default: choose them from
`current_a` with `pump` at `observe`, before `on`. Until they're set the CT's pump state is unknown, never "off", and at
`on` that also stops FR-P9's tripped state and FR-P7's auto-zero. The off current must be below FR-WP8's dry-run
level, or a dry run reads as a stop.

**FR-WP3. Start transient capture.** On each pump start, capture the current envelope at full
rate for a configurable window (default 2 s) and record: surge peak current, surge duration
(time to fall below a configurable multiple of steady running current), and whether more than
one surge occurred. Learn the
normal profile as the mean of the first 10 healthy cycles. On the Phase 2 path, the resolution is one
sample per 40 ms smoothed by the transducer's lag. That's enough to detect a start that
doubles in length, but not to measure the surge's shape. The Phase 3 fast path (§6.4) gives
8.3 ms per point. On the Phase 2 path the 20 A range clips the surge, so peak current is
recorded as clipped and used only as a relative value.

**FR-WP4. Control box degradation alert.** Alert when start-transient duration exceeds the learned
baseline by a configurable margin (default 2×), when repeated surges appear within a single start,
or when the trend in start duration rises monotonically over a configurable number of cycles (`pump_trend_n`, default 10, 5 to 20). The trend rule looks at
that many of the latest starts: none shorter than the one before, and at least 3 longer. A change of less than 80 ms, two samples, isn't a change.

**FR-WP5.** Per pump cycle, record start time, run duration, steady (mean), maximum and
deviation of running current, pressure at start and end, pressure rise rate, and the start-transient metrics.

**FR-WP5a. Pump health metrics.** The pump and starter health measures are surge peak,
surge duration, steady running current (mean after the start window) and steady current
deviation (its standard deviation over the cycle). Each is published per start or cycle and
against a baseline learned over the first healthy cycles. The contract reserves room for
further metrics (contract §3.4).

**FR-WP6.** Maintain cycles today, cycles per hour rolling, total run hours, total starts, mean
cycle duration, and duty cycle. Today starts at midnight US Eastern, daylight saving included, which is
fixed in firmware. The rolling figures start again at a boot, and stay unknown until enough time has been seen.

**FR-WP7. Short-cycle detection.** Alert when cycles per hour during sustained draw exceeds a
threshold (default 10/hr) or mean cycle duration falls below a threshold (default 30 s) — the
signature of a waterlogged tank or failed bladder. Both are judged over the last hour. The pump only starts on a
draw, so the count stands for "sustained draw", and the mean needs at least 3 complete cycles.

**FR-WP8. Dry-run / loss-of-prime.** Alert when running current falls significantly below the
learned band (default < 60 %), or when a run exceeds a maximum expected duration (default 15 min)
without P1 reaching cutout. No cutout pressure is configured, and the switch stops the pump at cutout, so a run
that passes the limit counts as not reaching it.

**FR-WP9. Overload / locked rotor.** Alert on current above a configurable multiple of learned
running current (default 1.4×) sustained beyond the start window for 2 s. It isn't judged until the current is learned.

**FR-WP10.** All pump conditions are **alarm-only**. AquaLink does not switch the pump.

**FR-WP11. CT plausibility.** The 0–10 V transducer has no live zero, so a broken wire or a
dead transducer reads the same as a stopped pump. Only the pump raises pressure, so if P1
rises by more than a configurable amount (default 15 psi within 5 min) while AI4 stays below
the on threshold, mark AI4 invalid and raise a CT fault. While AI4 is invalid, suspend
FR-P9's tripped-state detection and the pump analytics (FR-WP2 to FR-WP9).

### 5.7 Power and environment

**FR-PW1.** Sense mains presence on DI 3, fed by a small DC adapter plugged into the second
receptacle of the generator-backed outlet that feeds the UPS, beside the panel (D27). The AC
module draws from the UPS, so it can't see a utility loss itself.

- **Why generator-backed.** The sense drops during the 15–30 s transfer and returns when the
  generator picks up, which is exactly what FR-PW2 alarms on. An outlet that isn't
  generator-backed would see only utility outages (FR-PW3), and it isn't near the panel.
- **Adapter.** A 5 V USB adapter or a 12 V adapter. A 5 V adapter passes FR-DI2 on DI 3 (BN-03). Its 0 V ties to the DI common (FR-DI1).
- **An outage** starts when DI 3 reads absent, and ends once it has read present for 10 s without a break. A shorter
  return pauses the time absent and doesn't clear it, so mains that flaps can't put off the shutdown.
- **Unknown** (the DI read fails) is neither absent nor present. It adds no time, and starts and ends nothing.

**FR-PW2.** Because the generator transfers within 15–30 s, mains absence beyond a configurable
window (default 45 s) means **the generator failed to pick up**, not merely that utility power is
out. Alert with that specific meaning.

**FR-PW3.** Discrimination between a utility outage and a generator failure is **out of scope for
AquaLink** — there is no non-backed outlet nearby, and HA already has visibility of other modules
around the house. HA correlates.

**FR-PW4. Mains-loss shutdown.** The PST5 is a 350 VA unit intended for sub-minute bridging.
Running on it through the generator transfer is normal and triggers nothing. On mains absence
beyond a configurable delay (`mains_loss_delay_s`, default 45 s, tuned to sit just past expected generator
transfer), command the valve closed and cut UV power so the system reaches a known state before
the UPS is exhausted. Record the reason so recovery is clean. It acts only with the `mains`
feature at `on` (FR-C8).

- **It holds** until the outage ends or `mains` leaves `on`. It's saved in flash, so a reset doesn't end it. A reset before it
  fires starts the delay again.
- **Turning `mains` to `on` during an outage:** from `observe` the time so far counts, so past the delay it acts at once. From
  `off` it waits the whole delay. Check that `mains` reads present first.
- **Keep `mains_loss_delay_s` shorter than `uv_min_off_s`,** as the defaults are (45 s and 300 s). Otherwise a power-up
  with mains out can strike the lamp and then cut it.

**FR-PW5.** On mains restore, run a defined recovery: verify sensors, power UV, await ready, then
return the valve to `auto`. A latched fault from §5.4 or §5.5 blocks the valve
only: UV comes back in `auto`, and the valve stays closed until the panel clears the fault. In `manual`, UV and the valve stay off until each gets
a command. That's also so when the mode changes from `auto` to `manual` during the shutdown.

**FR-PW6. Passive UPS health.** Time every ride-through — how long the UPS carried the load before
mains returned or the mains-loss shutdown fired — and publish the trend. A declining ride-through is battery aging,
which gives the advance warning that walking in on a sounding UPS alarm does not. This requires no
additional hardware. The figure is the time absent. An outage whose start wasn't seen, or with an unknown spell in it, isn't recorded: a
short figure would look like an aging battery.

**FR-PW7.** Publish enclosure temperature (LM75) and **controller supply voltage** (INA226
bus voltage, which reads VIN). The INA226 doesn't measure controller current on this board.
The LM75 is for enclosure health only. On GateLink's StamPLC it typically reads 5–10° warmer
than ambient from board heating, so it can't give a freeze warning. FR-T3 does that.

### 5.8 Leak and anomaly detection

The yard hydrant tees in **upstream of the pressure tank**, so it draws water that never reaches
the filters, the valve, or Droplet. There is also a drain valve at the tank tee. The consequence
is that **pump run with zero metered flow is a legitimate operating state**, and the naive rule
"pump running and no flow means a leak" is wrong.

**FR-D1. Unmetered draw state.** Publish an `unmetered_draw` state when pump current is
present, Droplet is fresh, and derived flow has stayed below the deadband (FR-FL4) for a
debounce (default 15 s, longer than Droplet's 5 s cadence). This is a *state*, not an alarm.
Its possible causes are yard hydrant use, the drain valve left open, a leak between the pump
and the filters, or a leaking pump check valve. While Droplet is stale, the state is
`unknown`, not `true`. A Droplet message covers only the time before it, so the state turns `true` at the first one after the
debounce that still shows no flow. An unknown spell of 5 minutes or less doesn't end a draw, and its time isn't counted.

**FR-D2. Hydrant suppression.** Subscribe to a `hydrant_in_use` toggle published by HA (exposed as
a button in the phone app). While set, `unmetered_draw` is expected and does not escalate. The
toggle shall auto-expire after a configurable period (default 4 hours) so it cannot be left on
indefinitely. Time under the toggle doesn't count towards FR-D3's duration. A restart of the controller ends it.
**Open:** nobody will remember to set a button before using the hydrant, and only Jeff can see it (2026-12-25). HA-11
chooses another way before `unmetered_draw` stops being log-only.

**FR-D3. Unmetered draw escalation.** Escalate `unmetered_draw` to an alert when it persists
beyond a configurable duration without the hydrant toggle set (default 20 min), when it lasts beyond a shorter
configurable duration during the quiet window, 01:00 to 06:00 local time (default 5 min), or when it occurs at all
while away. The pump topping up the tank after someone uses water is an unmetered draw too, so a normal night would
otherwise raise it. A leak that runs the pump for less than that at a time doesn't raise it at night.

**FR-D4. Passive pressure decay.** While home, monitor decay passively. The conditions are:
valve open, derived flow below the deadband, no pump running, and pressure falling faster than
a configurable rate. Together they indicate a leak upstream of Droplet, which includes buried
yard lines and backflow through the pump check valve. **No active test is run while the house
is occupied**; the controller never closes the valve at night to test. P1 is compared over 5 minutes, or sooner after a 2 psi
fall, starting 30 s or more after the pump stops. There's no alert until the rate (`decay_rate_psi_min`) is set at
commissioning. Set it above what a draw just under the flow deadband does to the tank.

**FR-D5. Away decay test.** During away shutdown (§5.9) the system is static — valve closed, UV
off, pump breaker off — which makes decay measurement clean and unambiguous. Record the decay
curve and alert on decay exceeding a baseline established during commissioning.

- **It starts** once the system has been off for 5 minutes with the pump off, P1 at 10 psi or more and the house `away`.
  Set `away` before or during the shutdown. It doesn't need `away` after the start. A mains-loss shutdown isn't "system off".
- **It ends** after 24 hours, below 10 psi, or when the system comes on. A result needs 30 minutes or a 5 psi fall.
- **The baseline** is the rate of the first test of 30 minutes or more after a reset of it. A later test exceeds it once P1 has
  fallen 2 psi more than the baseline explains. There's no alert without a baseline.
- **The curve** is P1 in HA's history. The controller keeps the latest result.

**FR-D6. System health summary.** Publish one roll-up state (`ok`, `attention`, `fault`) with a
human-readable reason. HA shows the roll-up, and notifies for each alert at that alert's own level (FR-HA11).

**FR-D7.** All alerts are latched with timestamps, individually acknowledgeable, and rate-limited.
Latched *safety* faults (§5.4, §5.5) require the physical panel button; informational alerts may
be acknowledged from HA.

### 5.9 Home / away

**FR-HA1.** **Home Assistant is the master of home/away state.** HA publishes it to MQTT for
AquaLink and other consumers. Indigo plays no part and is being retired.

**FR-HA2.** If home/away state is stale or unavailable, firmware assumes **home** — the
conservative default, since it enables only passive monitoring. HA republishes the state
every 10 minutes. It's stale when nothing has arrived for 30 minutes (configurable) or when
`homeassistant/status` isn't `online` (contract §4.3). HA must retain that message, or a controller that reconnects never
sees it and stays at `home` until HA restarts.

**FR-HA3. Away shutdown is guided, not automatic.** Optional, with FR-HA4, and not needed for cutover (Jeff, 2026-12-28). For away periods over 24 hours the established
practice is a full manual shutdown. HA supports this with a guided sequence: prompt to close the
manual ball valve, turn the water system off (FR-A10, with FR-UV9's test), show the test result, then
prompt for the well pump breaker, confirming each step. It does not run autonomously on an away
signal. **It runs in HA**, as a script that sends `cmd/system`.

**FR-HA4. Away return is guided.** On return, an HA sequence confirms the breaker is on,
turns the water system on, waits for the valve to open, then prompts to open the ball valve, presenting the decay-test result gathered during the away period.

**FR-HA11. Notifications.** Every alert has its own level in HA, including those the controller adds later.
Changes that someone commanded, such as a planned shutdown and its valve close, share one "planned
change" level that only logs by default. A failed interlock test is never treated as planned. A mute that
covers safety faults ends by itself.

### 5.10 Home Assistant analytics

These live in `mc-home-assistant` as `packages/mc_aqualink_package.yaml`, next to the existing
`packages/mc_droplet_package.yaml`.

**FR-HA5. Volume accumulation.** **Built already:** the Droplet package has hourly, daily
and longer `utility_meter` helpers, a lifetime accumulator, and flow statistics.
Gallons since the filter change and since the lamp change are in the AquaLink package, reset by the
service actions (HA-03).

**FR-HA6. Filter fouling model.** Filter ΔP follows approximately `ΔP = K · Q^n`. HA collects
(flow, ΔP) pairs during qualifying flow per FR-FC2, where flow is derived per FR-FL3 and ΔP
is the interval mean per FR-FC1. HA maintains an estimate of **K** and reports **ΔP
normalized to a reference flow** (default 3 gpm, chosen to sit within commonly observed draws
given the pump's ~5 gpm ceiling).

**FR-HA7.** `n` is measured once at commissioning with clean cartridges by stepping through
several flow rates, then held fixed while only `K` is tracked. Fitting both continuously is
noisier and needs a wider flow spread than this system produces. Because the two cartridges are in
series with no tap between them, ΔP is aggregate; in practice the sediment filter dominates the
rise.

**FR-HA8. Filter service life.** Two limits, no gallons threshold — the cartridges have no
meaningful flow-rated capacity and life is driven by sediment load:
- **Time:** days since replacement against a configurable interval, default 180 days per observed
  practice.
- **Pressure:** normalized ΔP against a replacement threshold.

Consumption volume is recorded and trended for context, not as a limit.

**FR-HA9. Tank drawdown.** Volume delivered to the house between pump cut-out and the next cut-in
is the tank drawdown. Compute it from Droplet volume across that interval, valid only when
`unmetered_draw` was not asserted. Baseline at commissioning and trend it — a steady decline
indicates precharge loss or a failing bladder, caught well before short cycling appears.

**FR-HA10. Flow-based leak detection.** Continuous-flow alerting (default above 0.5 gpm for
30 min), and quiet-window micro-leak detection above the zero-flow noise floor (FR-FL4).
Droplet's own `high_leak` and `low_leak` alerts are kept as an independent second opinion,
not replaced. All of it is log-only until FW-18.

The continuous-flow run survives dips of up to 60 s. It ends when Droplet is lost or a
message is more than 2 minutes late. The quiet window is 01:00 to 06:00, and gives one
verdict each morning:

| Verdict | Rule |
|---|---|
| `trickle` | The third-lowest of the ten half-hour averages is 0.005 gpm or more. Averaging over half an hour finds a steady leak of about 0.01 gpm (14 gal/day), well below the per-message deadband |
| `cycling` | Five or more draws of 0.2 gal or more, with at least two thirds of the sizes and two thirds of the spacings within 25% of their medians. This is a leaking flapper refilling the tank |
| `normal` | Neither |
| `no_data` | Fewer than eight half hours have 20 minutes of data |

A flapper that refills less than about once an hour doesn't give five draws in the window, so
this detector misses it. One mixed with other night use may also be missed if it refills
slowly.

**First test case.** The night of 2026-11-10 to 11-11 has draws of about 0.8–2.1 gal at
irregular intervals. Earlier versions of this document read that as a leaking flapper. It was
normal use (confirmed 2026-12-11), and the detector returns `normal`. No real leak has been
recorded, so the `trickle` and `cycling` rules are tested only against leaks added to
recorded data.

**FR-HA11. Consumption and pressure-sag trending.** Trend household consumption over time, and
correlate draw against pressure sag to characterize the system curve at specific fixtures.

### 5.11 Water temperature

The firmware is part of the full build, and the probes are fitted after Phase 1B (D33, D34).
Information and alerts only: no temperature reading moves the valve or switches UV.

**FR-T1.** Measure three temperatures with external probes on the Waveshare (§6.2), and publish
them in °F at 0.1° resolution:

| Probe | Place | Purpose |
|---|---|---|
| Tank | Pressure tank's steel shell, low, under foam | Water temperature |
| UV chamber | Viqua's metal chamber body, under foam | Chamber temperature, including heating when no water flows |
| Pipe air | Air beside the most exposed pipe | Early freeze warning. 20 gal of water cools slowly, so a pipe can freeze before the tank reads cold |

**FR-T2. Conversion and validity.** Compute each thermistor's resistance from its channel's
ratio to the 5 V rail on AI3, so rail drift cancels, subtract the 1 kΩ series resistor (§6.2),
then convert with the probe's published constants. Average over 10 s. A reading near 0 V
means an open probe or a lead shorted to ground, and one near R2 / (R1 + R2), about 0.91 of the
rail, a shorted probe; either marks that probe invalid and raises a warning. Firmware takes a ratio below 0.01 as
open and a probe below 300 Ω as shorted. A fault needs 1 s of bad readings, and 1 s of good ones ends it. A stale Waveshare or an
invalid rail (FR-P4) marks all three invalid, without a warning per probe. Target accuracy is
±2 °F after calibration (FR-C7).

**FR-T3. Freeze alert.** Alert when the tank or pipe-air probe is below `freeze_f`
(default 40 °F), naming the probe. FR-T2's warning, this alert and FR-T4's are raised after 30 s and resolve
after 60 s. The two temperature alerts have 2 °F of hysteresis.

**FR-T4. UV chamber high temperature.** Alert above `uv_chamber_high_f`. It has no default and
the alert stays off until it's set, after a few weeks of readings show what's normal.

---

## 6. Hardware design

### 6.1 I/O allocation

| Channel | Assignment | Notes |
|---|---|---|
| AC module relay | Viqua AC power | 120 VAC, NO, 10 A rated |
| Relay 1 | Valve 12 V | NO contact, downstream of Viqua NO (FR-V1) |
| Relay 2–4 | Spare | Switched from HA once enabled (FR-A9). Never wired into the valve branch on the installed panel |
| DI 1 | 12 V present at valve | Driven by the valve branch |
| DI 2 | Viqua NC — "UV not ready" | Driven by the valve branch through COM; always live per FR-UV2 |
| DI 3 | Mains present | Adapter on the generator-backed, non-UPS receptacle beside the UPS (FR-PW1) |
| DI 4 | Legacy pump current switch | Fed from the valve branch. Commissioning cross-check, then spare |
| DI 5 | Valve branch present | Downstream of the valve supply and branch fuse, ahead of Viqua COM (FR-V8) |
| DI 6–8 | Spare | Read in HA once enabled (FR-DI4). Leak sensors, float switch |
| DC power terminal (+, −, C) | DI common | C is the DI common, where the valve supply's 0 V also lands (§6.5, D25, D31) |
| PWR-485 | Waveshare Analog Input 8CH (B) | RS485 A/B and the Waveshare's 12 V and GND (D25). See §6.2, §6.3 |
| Grove port A | 5 V for P1 and P2 | Power pin only, unfiltered (§6.5, D22) |
| GPIO.EXT | Unavailable | Passed through by the AC module, but blocked by the 120 V breaker beside it in the panel layout (BN-01). Kept for the Phase 3 fast path (§6.4) only if the breaker moves |
| Button (panel) | Physical fault clear | Required by FR-UV6 and FR-UV8 |

### 6.2 Analog front end

**Selected: Waveshare Modbus RTU Analog Input 8CH, variant (B)** (D14). Waveshare's page
lists it as SKU 25767, but retailers don't always agree, so check the SKU when ordering. Buy
a spare.

| Spec | Value |
|---|---|
| Channels | 8, single-ended or differential, range set per channel |
| ADC | 12-bit, with oversampling and digital filtering. The part isn't published. Probably the module MCU's own SAR ADC referenced to 3.3 V, inferred from the conversion formula below |
| Raw code to input voltage | `code × 3300 / 4095 / (10/32.4)` mV, from Waveshare's wiki |
| Accuracy | ≤ 0.3 % |
| Refresh | 25 Hz, per channel (measured, BN-06) |
| Ranges, (B) | 0–10 V, 2–10 V, 0–20 mA, 4–20 mA (499 Ω shunt), raw code. A jumper per channel inside the case selects voltage or current |
| Isolation | RS485 power and signal isolated. No kV rating. Analog channels share a ground |
| Supply | 7–36 VDC, about 0.4 W |
| Interface | Modbus RTU; 4800–256000 baud; default 9600 8N1, address 1 |
| Register map | `3x0000–0007` data (FC04, mV or µA); `4x1000–1007` range code; `4x2000` baud/parity; `4x4000` address; `4x8000` firmware version |

**Why (B) and not the standard variant.** The standard variant's voltage ranges are 0–5 V and
1–5 V, with an effective full scale of about 5.08 V. That clips the 5 V rail reference on
AI3. (B) reads to about 10.7 V. Resolution on pressure is 2.61 mV per count, about
0.065 psi, which is still far below the transducers' ±1–2 psi error. The module's 0.3 %
gain and offset error, about 0.75 psi on this range, is removed by two-point calibration
(FR-C3) and the ΔP auto-zero (FR-P7).

**Resolution on the 0–10 V range (D24).** The MIPAN's 4 V span covers about 1530 counts,
roughly 1.4 bits fewer than a range fitted to it. That's still 0.065 psi per count, before the
module's oversampling:

- 8× finer than the 0.5 psi publish deadband (FR-P8), and 15–30× finer than the
  transducers' own error.
- Quantization noise is 0.019 psi (1σ), and the FR-P5 rolling means average it further.
- One count on the rail reference is 0.05 % of the ratio, about 0.04 psi at 60 psi.

What limits ΔP is transducer offset drift (handled by FR-P7) and the module's noise floor
(bench step 2), not the step size.

Channel assignment:

| Ch | Signal | Mode | Wiring |
|---|---|---|---|
| AI1 | P1 | 0–10 V | Differential. AIN− to the transducer return at the 5 V common |
| AI2 | P2 | 0–10 V | Differential, same |
| AI3 | 5 V transducer rail | 0–10 V | Differential across the transducer rail, at the node the transducers see |
| AI4 | Pump current, CCT40-203 | 0–10 V | No jumper. The input loads the CT by about 3.5 %, corrected in firmware (FR-WP1) |
| AI5 | Reserved | — | Phase 3 option (§6.4) |
| AI6 | Tank temperature | 0–10 V | Thermistor divider, below. Resistors fitted at cutover, probes later |
| AI7 | UV chamber temperature | 0–10 V | Same |
| AI8 | Pipe-air temperature | 0–10 V | Same |

**Thermistor dividers (D33).** Each channel has this circuit, on a small input board beside the
Waveshare. The probes are waterproof 10 kΩ NTCs on 2 m leads.

```
5 V transducer rail ── R1 1 kΩ ── NTC probe ──┬── AIN+
  (the node AI3 measures)                     ├── R2 10 kΩ ──┐
                                              ├── C1 100 nF ─┤
                                              └── C2 (spare) ┤
5 V common ──────────────────────────────────────────────────┴── AIN−
```

- **R1, 1 kΩ 1 %,** protects the rail that feeds P1 and P2. If the probe's 5 V lead shorts to
  earthed metal, R1 limits the current to 5 mA. Ignored in the conversion, it would make 77 °F read
  about 4 °F low, so FR-T2 subtracts it.
- **R2, 10 kΩ 1 %,** stays on the low side. The input's own impedance sits in parallel with it, so
  it folds into one effective resistance per channel that FR-C7 calibrates.
- **Measure R1 and R2 before fitting them.** The values are the channel's starting constants.
  Uncorrected, 1 % on R2 would be about 0.4 °F.
- **C1, 100 nF X7R ceramic, 16 V or more,** goes close to the AIN+ and AIN− terminals. It handles
  RF and spikes on the leads. Its cutoff is about 300 Hz, so the FR-T2 average deals with 60 Hz.
- **C2 is an empty position.** If the bench shows noise, fit 10 µF X7R ceramic (cutoff about 3 Hz).
  Don't use an electrolytic, whose leakage can shift the reading.

A typical probe (β 3950) gives about 1.1 V at 32 °F and 2.4 V at 77 °F, or roughly 0.1 °F per
count. An open probe gives 0 V and a shorted one about 4.5 V. Each divider draws at most 0.5 mA
from the rail. The probes must be electrically insulated from the metal they touch. Ground any
cable shield at the board end only.

**Commissioning configuration:** write the range codes to `4x1000–1003`, set 115200 baud
with no parity in `4x2000`, and keep the factory address, 1. The service console's
`modbus commission <current baud> confirm` does this (FW-10). The wiki's two tables disagree on the
even/odd parity codes, so use no parity. Read `4x8000` and log the firmware version.

**Bench verification (RISK-1):**

The installed MIPANs stay in the water system (D28). Every step runs on the bench before
they're rewired: steps 1–3 with a voltage source, steps 4 and 6 with a spare MIPAN, and step
5 with the CCT40-203 and a known load.

1. **Refresh behavior.** Poll at 100 Hz with a slow ramp on one channel and a fixed level on
   the others, and count value changes per channel per second.
2. **Noise floor** at a fixed input, over 10 minutes.
3. **Linearity.** Run a five-point check across 0.5–4.5 V against a reference meter
   (FR-C3).
4. **Loading.** Confirm the MIPAN outputs are unchanged when connected. The input impedance
   isn't published.
5. **CT loading on AI4.** With a known current through the CCT40-203, read its output
   open-circuit, then landed on AI4. Dwyer requires a load of at least 100 kΩ (1 MΩ
   preferred), and the Waveshare's input impedance isn't published. A difference of more
   than about 1 % needs an op-amp follower buffer, or a firmware gain if the loss is a fixed
   fraction (RISK-10). BN-07 found a fixed fraction.
6. **Transducer rail noise.** No scope is needed: the Waveshare is the instrument. Repeat
   step 2 with P1 and P2 on the unfiltered Grove 5 V, and record the spread of AI3 and of the
   FR-P2 ratios. If the ratio noise approaches the 0.5 psi publish deadband (FR-P8), add the
   RC filter and repeat; if it's still too noisy, use the 12 V → 5 V linear regulator
   (§6.5, RISK-11).

### 6.3 RS485 bus

The PWR-485 bus carries the Waveshare and, if added later, an energy meter. Distinct slave
addresses, **115200 baud** (changed from the module's 9600 default at commissioning),
termination at the physical ends. One FC04 read of 8 registers is about 29 bytes, or roughly
2.5 ms plus turnaround. At 25 Hz that uses about 10 % of the bus, which leaves room for an
energy meter at 1–2 Hz.

**Connector.** PWR-485 carries A/B and the Waveshare's 12 V and GND (D25), on a 3.96 mm
connector fitted 2026-12-18. It replaced the temporary single-pin crimps (RISK-14).

### 6.4 Pump current sensing

Pump current is sensed in phases (D15):

**Phase 2 — CT transducer into the Waveshare (selected: Dwyer CCT40-203, D23).** The
transducer goes around one hot leg of the pump feed and lands on AI4 at 0–10 V. It's
self-powered from the measured conductor and average-responding, with jumper ranges of 10,
20 and 50 A and 1 % accuracy.

**Selection criterion: response time of 250 ms or faster**, because many RMS and
average-responding transducers take 100–600 ms and would smear the start envelope.
Distributors list the CCT40-203 at 250 ms to 90 %, which just meets the criterion. Confirm
it on Dwyer's own datasheet before purchase. This path delivers on/off, running current,
dry run, overload, short cycling, and coarse start-duration trending.

- **Range: 20 A.** A 3/4–1 hp 240 V submersible draws roughly 5–8 A running, which sits at
  25–40 % of scale with ±0.2 A accuracy. The 1.4× overload threshold (FR-WP9) stays in
  range. The start surge, several times running current, clips; its duration is still
  measured, and at a 250 ms response the peak is smeared anyway. The 50 A range would fit
  the surge but loosens running-current accuracy to about ±8 %.
- **Why not the 4–20 mA version.** The Waveshare's current mode uses a fixed 499 Ω shunt,
  which drops 10 V at 20 mA. A loop-powered transducer needs another 8–12 V on top, so the
  loop needs about 24 V, which the 12 V-only power plan doesn't have. It also costs more.
  Its advantage is a live zero, and FR-WP11 covers that in firmware.
- **Loading.** Dwyer requires a load of at least 100 kΩ. The Waveshare's 0–10 V input
  impedance isn't published, so bench step 5 (§6.2) checks it.
- **Core type.** The CCT40-203 in hand is solid-core, so the pump conductor is disconnected and
  threaded through it at cutover. The Hawkeye H800 is solid-core too.
- **Not true RMS.** That's fine for a motor's sinusoidal current. Dwyer's CCT60/70 series
  is the true-RMS alternative if the waveform proves distorted.

**Phase 3 option — fast path for transient detail.** A raw CT, such as a 30 A / 1 V type
with a built-in burden, feeds a small conditioning board with a bias divider and an
anti-alias filter. That board drives an ESP32-S3 ADC pin on GPIO.EXT, sampled at 2 kHz or
more, and the firmware computes RMS per half-cycle (8.3 ms per point). The ESP32 SAR ADC is
nonlinear, but transient detection depends on timing and envelope shape, not absolute
accuracy. The AC module passes GPIO.EXT through (BN-01), but in the panel layout the 120 V
breaker feeding the AC module blocks the connector, so this path needs the breaker moved
first. The conditioning board must also fit the screw-terminal rule (§6.5), for example on
a DIN carrier. AI5 stays reserved for this path.

**Option B — deferred.** A DIN Modbus energy meter (Eastron SDM120CTM, or SDM630MCT-ETL which is
ETL listed by Intertek and handles single-phase three-wire; IAMMETER WEM3080T is a third path
purpose-built for US split-phase with its own HA integration). Adds true RMS voltage, real power,
power factor, and kWh. Polled at 1–2 Hz it cannot see start transients, so it complements rather
than replaces the paths above. Can be added to the same RS485 bus at any time.

### 6.5 Power, enclosure and installation

**Power domains.** Everything runs from the AC module except the valve branch, which has its
own 12 V supply (D31), and mains sense, which must stay off the UPS (FR-PW1).

| Domain | Source | Loads |
|---|---|---|
| Controller 12 V | StamPLC AC module, 12 V / 1 A (12 W), fed from a **UPS outlet** | StamPLC, Waveshare (from PWR-485), relay coils |
| Valve branch | **Valve 12 V supply**: the existing 12 V, 2 A wall supply, on a **UPS outlet**, through a 1 A slow-blow fuse | Viqua COM → NO → Relay 1 → valve; legacy pump switch (DI 4); DI wetting current for DI 1, DI 2, DI 4 and DI 5, which sense it |
| Transducer 5 V | StamPLC Grove 5 V, unfiltered (D22) | P1, P2; AI3 measures it |
| Mains sense | 5 V USB or 12 V adapter on the generator-backed, **non-UPS** receptacle beside the UPS | DI 3 only |

**12 V tap point (D25, revised 2026-12-18).** The Waveshare takes its 12 V and GND from the
StamPLC's PWR-485 port, on the same connector as A/B. It's the same internal 12 V bus as the
DC power terminal, but behind the port's 2 A fuse. That fuse protects the wiring; it's rated
above the AC module's 1 A, so a short on this feed can still pull the controller down
(RISK-13). That's accepted: the panel is in a watertight enclosure, internal wiring is
strapped down, and power connections are checked for shorts before the first live power-up.
The valve branch has its own supply (D31).

**12 V budget.**

| Load | Estimate | Basis |
|---|---|---|
| StamPLC, working | 0.6 W | M5Stack: 47.8 mA at 12 V |
| Wi-Fi TX peaks and backlight | +1.0 W | Allowance |
| Relay 1 coil (valve), normally on | 0.4 W | Typical 5 V relay coil |
| AC module relay coil (Viqua), normally on | 0.4 W | HF3FF standard coil, 360 mW |
| Waveshare 8CH (B) | 0.4 W | Datasheet |
| P1 + P2 through the onboard 5 V | 0.1 W | About 5 mA each, with conversion loss |
| CCT40-203 | 0 W | Self-powered |
| **Total, steady worst case** | **≈ 3 W** | **About 25 % of 12 W** |

The valve and the DI wetting current now draw from the valve supply (D31). That leaves the
controller about 9 W, which covers a 12 → 24 V wetting boost if FR-DI2 calls for one.

**Valve supply budget.** The valve draws 0.692 A at most over a 250 ms window during an open
(DP-01) and about 0.42 A held open (rated ~5 W), plus about 10 mA for the DI wetting current
and the legacy pump switch. The 2 A supply gives about 3× margin over the travel current
and headroom for the unmeasured start-up peak. It ran the valve, the Mimo2+ and the Zen17
together for years; after cutover it carries the valve branch only.

**12 V rules.**

- **Nothing else connects to the controller 12 V node.** M5Stack warns against any other
  power source when the AC module powers the system. The mains-sense adapter drives DI 3
  only, and the valve supply drives the valve branch only. Each one's 0 V ties to
  EXCON_COM; neither + ever touches VIN.
- **The valve has its own supply (D31).** DP-01 measured 0.692 A during an open, which with
  the controller's own 0.25 A is 94 % of the AC module's 1 A before the start-up peak
  (RISK-12). The valve supply is the existing 12 V, 2 A wall supply, already on the UPS;
  the enclosure has no room for a DIN supply. Off the UPS, a mains outage would drop the
  branch and latch FR-V8. Its cable enters through a gland and lands on screw terminals,
  and its plug is retained so it can't work loose, which would also latch FR-V8.
- **Fuse the valve branch:** 1 A slow-blow, which keeps the 0.692 A travel current at 69 %
  of rating and rides through the start-up peak. It's half the supply's 2 A, so a short or
  a partial fault in the field wiring opens the fuse. A fuse at the supply's limit wouldn't:
  the supply would sit in current limit, possibly at a voltage DI 5 still reads as live.
  DI 5 reports a blown fuse (FR-V8). The controller isn't affected. The
  legacy pump switch on DI 4 is on the same branch, so a lost branch also drops DI 4.
- **No brownout test is needed (2026-12-19).** The valve's current never flows through the
  controller's 12 V, so valve travel can't pull VIN down.

**5 V rules.**

- **The Grove 5 V is behind an LPW5209 current-limit switch** dedicated to the Grove ports,
  with 10 µF at its input, 22 µF at its output and 10 µF at the Grove pin. That's decoupling,
  not filtering: with no series resistance it doesn't attenuate the onboard converter's ripple
  from the ESP32, display and Wi-Fi loads. FR-P2's ratio doesn't fully cancel that ripple,
  because the Waveshare samples AI1–AI3 in sequence, not at the same instant.
- **No filter by default (D22).** The transducers draw about 10 mA, and the FR-P5 rolling means
  average fast ripple. Bench step 6 (§6.2) decides.
- **Fallback 1: RC filter**, about 10 Ω in series, then 100 µF and 100 nF. At 10 mA the drop is
  about 0.1 V, which FR-P2 measures out. AI3 measures at the node the transducers see, so a
  filter added later sits inside the measurement.
- **Break it out on screw terminals** through a Grove-to-screw-terminal adapter inside the
  enclosure, using the power pins only.
- **Fallback 2: a 12 V → 5 V linear regulator** on a DIN carrier, which dissipates about
  70 mW at 10 mA. Use it if the filtered Grove rail is still too noisy in bench step 6.
- **Grounding.** The transducer common is now the controller's 0 V, which bridges the
  Waveshare's analog isolation. That's acceptable with one isolated source and everything at
  SELV. Keep the differential wiring. If the MIPAN case is tied to its ground pin, the
  plumbing bonds 0 V to earth at that one point, so add no second earth path.

**Enclosure.**

- DIN rail in an enclosure adjacent to the existing Viqua and valve wiring.
- **All external connections land on screw terminals.** No soldered pigtails crossing the panel.
- Mains conductors physically segregated from sensor wiring; shielding where runs parallel
  power. The Viqua's mains feed goes through the AC module, not the StamPLC's relay terminals.
- AquaLink must survive the outage it reports on, so the AC module and the valve supply
  are fed from the UPS.

### 6.6 Digital inputs

The StamPLC inputs are EL3H4 optocouplers behind 6.2 kΩ, with 6.2 kΩ shunted across each
input, and **all eight share one common (EXCON_COM)**. GateLink's analysis
(`LoRa-RAN/docs/gatelink/StamPLC-el3h4-input-analysis.md`) found that 12 V drive is
marginal for a worst-case part. All four live AquaLink inputs are driven at about 12 V, and
DI 2 is the safety sense.

**FR-DI1. Shared common.** All inputs must use the same wiring method. AquaLink uses
**sourcing** wiring: COM (the C pin of the DC power terminal) goes to 0 V, and each signal
drives its input high. DI 1, DI 2, DI 4 and DI 5 are driven by the valve branch, from the
valve supply (D31), and DI 3 by the mains-sense adapter. **The valve supply's 0 V and the
mains-sense adapter's 0 V both tie to the controller's 0 V at EXCON_COM.**

**FR-DI2. Input margin.** Drive the input from an adjustable source and record the
terminal voltage at which it drops out. The 6.2 kΩ shunt across the LED takes its share
first, so the LED current is about (V − 2·Vf) / 6.2 kΩ with Vf about 1.0–1.1 V. Direct
drive is acceptable if the LED current at the lowest drive voltage is at least twice the
current at dropout: dropout below about 7 V for a 12 V input, and below about 3.4 V for a
5 V input at USB's 4.75 V minimum. Otherwise, buffer that input with a MOSFET or an
interposing relay switching a 24 V wetting rail. That approach also changes FR-DI1's wiring
method, so the decision covers all inputs together (`StamPLC-input-conditioning.md`).
BN-03 measured DI 3 at about 2.45 V; the 12 V inputs take GateLink's result (still on at
5.25 V). No input needs buffering.

**FR-DI3.** Debounce every input in firmware. The input's RC filter (1 µs) is not a contact
debounce.

**FR-DI4. Spare inputs.** DI 6–8 are debounced like the others and published to HA as on/off
sensors, each with a local enable setting, default off. They're information only: nothing in the
interlock or the features reads them.

---

## 7. Software design

### 7.1 Structure

```
src/
  main.cpp              — setup (early relay-off first), task creation
  app/tasks.cpp         — the tasks (§7.2); broker connection and LWT
  config/               — compile-time defaults, NVS-backed runtime config
  board/                — StamPLC board layer, copied from GateLink (relays, DI, display,
                          buttons, RTC, INA226, LM75); AC module relay expander
  comms/
    modbus.cpp          — RS485 master, Waveshare driver, polling scheduler, staleness
    publish_gate.cpp    — publish throttling
    discovery.cpp       — HA MQTT Discovery payloads, one per group of entities
    discovery_run.cpp   — sends them in order after each connection
    commands.cpp        — inbound command handling and validation
    droplet.cpp         — Droplet subscription, derived flow, deadband, freshness
  sensors/
    pressure.cpp        — scaling, ratiometric correction, filtering, auto-zero
    temperature.cpp     — thermistor conversion, probe validity (§5.11)
    pump.cpp            — current, cycle detection, start-transient capture
    power.cpp           — mains sense, ride-through timing
  logic/
    interlock.cpp       — UV/valve state machine, dwell and min on/off times, latched faults,
                          UV sense plausibility
    diagnostics.cpp     — pump rules (§5.6)
    leaks.cpp           — unmetered draw, hydrant, decay (§5.8)
    commission.cpp      — what the commissioning commands report, drawdown (FR-C4)
  ui/
    display.cpp         — status pages
    buttons.cpp         — local actions, physical fault clear
  storage/
    nvs_store.cpp       — config, calibration, latched fault state
    flashlog.cpp        — event and log rings, on the storage partition
    capture.cpp         — high-rate capture (FR-DX3)
  service/
    ota.cpp             — authenticated upload, signature check, rollback (FR-C5)
    console.cpp         — TCP service console (FR-DX6)
```

### 7.2 Tasking

| Task | Rate | Responsibility |
|---|---|---|
| `io` | 25 Hz | Modbus polling, DI read, relay writes. **The only task that touches the internal I²C bus.** Timing-critical; never blocks on the network |
| `logic` | 2 Hz | State machines, interlocks, diagnostics, alert evaluation |
| `comms` | event / 1 Hz | MQTT publish and subscribe, Droplet ingest, Wi-Fi supervision |
| `ui` | 10 Hz | Display and buttons (relays and backlight go through `io`) |
| `store` | 10 Hz | Event and log ring writes; throttled NVS commits, at most one a minute |

**Hard rule:** the `logic` task never blocks on network I/O. Comms failures are observed as state
flags.

### 7.3 Autonomy

**FR-A1.** All protective behavior executes with Wi-Fi and MQTT down.

**FR-A2.** On MQTT loss, continue locally, buffer events to the flash event ring (D29),
publish a summary on reconnect (`event/outage`) — not a full replay of high-rate data.
Events are boots, alerts, UV and valve changes, commands, panel actions, setting changes, the
broker link and clock steps. They're recorded whether or not the link is up, and the summary is
worked out from the ring, so a reboot during the outage doesn't lose it. The ring holds 128 KB,
1,300 events or more. A write cut off by power loss costs only that record. Writes are budgeted
so that a storm can't wear out the flash; safety alerts, boots and panel actions are exempt, and
what's left out is counted.

**FR-A3.** MQTT LWT marks the device offline; every entity uses availability topics.

**FR-A4.** Hardware watchdog enabled; a firmware fault reboots to the state FR-A8 allows, with
latched faults preserved. By default that's valve closed and UV power held.

**FR-A5.** Inbound commands are validated and range-checked; malformed commands are rejected and
logged, never partially applied.

**FR-A6.** No inbound command may clear a latched safety fault (§5.4, §5.5).

**FR-A7. Relays first.** The first thing `setup()` does is put every relay in a known state: the
AW9523B output latch, and the AC module expander's `REL_EN`. Nothing else runs before it. It
writes every relay off, except one that FR-A8 says to hold. A CPU reset doesn't reset the
expanders, so without this write the relays would stay wherever they were. On the bench it
lands about 170 ms after a software reset and 240 ms after a panic (BN-02). After a chip reset
the AC module's expander answers about 6 ms after GPIO 3 goes high, so the write retries for up
to 20 ms. Log the write's result for a console that attaches later.

**FR-A8. Relay state through a warm reset (G9, D32).** A warm reset is any CPU reset: software
(OTA, console reboot), panic or watchdog. Two persisted settings decide what each relay does:

| Setting | Values | Default |
|---|---|---|
| `uv_reset` | `off`: UV powers off. `hold`: the AC relay stays as it was, with no lamp cycle | `hold` |
| `valve_reset` | `close`: closes and waits, per FR-V9. `reopen`: closes, then resumes the open request once the interlock is validated. `hold`: stays open through the reset | `reopen` |

| Option | `uv_reset` | `valve_reset` | Lamp cycle | Water interruption |
|---|---|---|---|---|
| A | `off` | `close` | Yes | Until someone acts, in `manual` |
| **B (default)** | `hold` | `reopen` | No | About 30–40 s, mostly FR-V6's dwell |
| C | `hold` | `hold` | No | None |

- **The valve depends on UV.** With `uv_reset` at `off`, the Viqua contact drops the valve's
  12 V, so `reopen` and `hold` act as `close`.
- **The hardware interlock is unaffected.** The Viqua contact stays in series (R-LEGACY-1), so
  a held Relay 1 can't keep the valve open when UV isn't ready.
- **A saved record decides, checked before any relay is held.** Firmware keeps the relay
  states, both settings, the interlock's timers and the latch state in RTC memory, which
  survives a CPU reset but not a power loss. It's versioned and checksummed. If it's missing,
  invalid or from an incompatible version, or the expanders' latches don't match it, every
  relay goes off.
- **A latch in either place counts.** One that's in the record but not in flash is set again and saved. The record never
  clears one that's in flash (FR-UV7).
- **A latched safety fault always closes the valve,** whatever the settings. UV may still hold,
  since a latch never turns UV off.
- **Timers carry over:** UV on-time, warm-up progress, whether the Viqua has been ready, how
  long the valve branch has been live, and the valve's open time. A reset can't restart the
  warm-up window, hide a lost-ready fault (FR-UV6) or count a lamp start that didn't happen
  (FR-UV5).
- **An off or a close in the record wins over flash,** whether or not UV holds (FR-A10), and so does the lock. The
  record marks it as one, so a missing record, which also reads as off, can't keep a saved `on` from coming back.
- **Validation has a 10 s limit.** If the inputs haven't settled and the interlock hasn't run
  within 10 s of boot, every relay goes off.
- **Crash-loop guard.** The third panic or watchdog reset within 10 minutes turns every relay
  off. In either control mode they stay off until a command or a panel enable. Planned
  restarts don't count.
- **Spare relays (FR-A9)** are in the same record. A valid record holds K2–K4 as they were; if
  they differ from it, that's a mismatch, and every relay goes off.
- **Chip resets aren't covered.** Power-on, brownout and USB resets drop both relays in
  hardware (§4.4). If the record is still readable, its latches, lock, off and close still count.
- **Set from HA or the service console,** confirm-guarded (FR-C1), and reported in `state/health` with what the last boot did. A change
  takes effect at the next reset and moves no relay.

The display library pulses GPIO 3 during startup, which resets both expanders and would drop a
held relay. Firmware must start the display without that pulse. BN-08 proved this on the bench
(2026-12-19): both relays held through all 40 repeated resets, and the valve relay's contact never
read below 12.14 V. The AC relay's contact had no load, so it's watched at cutover (DP-02).

**FR-A9. Spare relays (D36).** Relays 2–4 can be switched `on` and `off` from HA, for bench use and
future needs.
- **Enabled one at a time:** each has a setting, default off, changed from HA or the service
  console (FR-C1). A disabled relay stays off and refuses commands.
- **Never the safety relays:** no spare-relay command can name Relay 1 or the AC relay, and nothing
  about a spare reaches the interlock.
- **Through a reset:** as FR-A8 says, with the other relays.
- **Losing the link changes nothing:** a spare keeps its last state while MQTT or Wi-Fi is down.
- **Wiring rule:** on the installed panel, no spare relay is wired into the valve branch or across
  the Viqua contact. That would put a firmware-driven contact where the interlock relies on an
  independent one (R-LEGACY-1). On the bench, with no valve connected, K4 stands in for the Viqua.

**FR-A10. Water-system control (D37).** One on/off control for UV and the valve together, from HA, the
panel or the console, in both control modes.
- **`on`:** UV on, and the valve opens through the interlock when UV is ready. Refused while a
  safety fault is latched.
- **`off`:** a planned UV-off with the interlock test (FR-UV9). The valve closes with it.
- **Off is saved.** No boot, reset, mains return or mode change turns the system back on. It's saved even if the
  inputs haven't settled yet.
- **If flash can't be written,** an off, a close and the lock still outlast a warm reset, through FR-A8's record. A
  power cut then brings back what was saved last, which in `auto` can be on and unlocked. So after three failed writes
  in a row, about 15 s, `save_failed` is raised until one succeeds. Firmware tries again after 5 s, then at longer
  intervals up to 5 min, and at once with each new change.
- **Anyone can undo anyone's off,** from HA, the console or the panel, unless the panel is locked.
- **Panel lock.** Set and removed only at the panel, and saved through a power loss. While it's on, HA and
  the console can't turn on the system or UV, or open the valve, and HA shows why. They can always turn off and
  close. The panel works as normal. It protects someone working on the plumbing, who has to remember to set it:
  the closed manual ball valve is the real protection.
  - **Locking moves nothing.** It stops commands, not the automatic control: with the system on in `auto`, water
    still returns by itself after a power cut. For plumbing work, turn the system off, then lock.
  - Operating settings and spare relays stay available, because none of them can turn on UV or open the valve.
  - HA sends a reminder each day while it stays locked.
- **If the saved record can't be read,** the system starts off and unlocked, with a `config_reset` alert (Jeff,
  2026-12-23). The first boot writes the record, so one that's missing on a unit with anything else saved is treated
  the same. A new or erased unit raises nothing.
- **Progress is published:** what it's waiting for, the seconds left, and whether the latest change was
  commanded.
- UV and the valve also keep their own commands (FR-V5), for service.

### 7.4 Time

RX8130CE RTC across reboots, NTP when available (hourly, and each result is written to the RTC). Service-life and cycle analytics track monotonic
elapsed time independently of wall clock so an NTP step cannot corrupt totals.

---

## 8. MQTT and Home Assistant integration

### 8.1 Topics

Base: `aqualink/<device_id>/`. `device_id` is a configured name, default `aqualink`.
Payload fields, units, cadence, command validation and the Discovery entity list are in the
[MQTT contract](./mqtt-contract.md), which is authoritative for the wire format.

| Topic | Direction | Content |
|---|---|---|
| `status` | pub, LWT, retained | `online` / `offline` |
| `state/pressure` | pub | P1, P2, ΔP, offset, validity, qualifying flag, per-interval ΔP mean |
| `state/pump` | pub | on/off, current, cycle stats, start-transient metrics |
| `state/uv` | pub | power state, ready, lamp hours, latched fault, sense fault |
| `state/valve` | pub | state, mode, 12 V sense |
| `state/power` | pub | mains present, ride-through history, enclosure temp, supply voltage |
| `state/temperature` | pub | tank, UV chamber and pipe-air temperatures, probe faults (§5.11) |
| `state/anomaly` | pub | unmetered draw, decay rate, low-pressure warning, Droplet freshness |
| `state/system` | pub | Water-system state, what it's waiting for, panel lock, last interlock test (FR-A10, FR-UV9) |
| `state/health` | pub, retained | roll-up, active alerts, reasons |
| `state/config` | pub | Current runtime configuration (FR-C1) |
| `event/outage` | pub | Summary after each reconnect (FR-A2) |
| `event/command` | pub | Result of each inbound command: accepted, deferred, rejected (FR-A5) |
| `diag/raw` | pub | Raw diagnostics, only while enabled (FR-DX2) |
| `cmd/system` | sub | `on` / `off` (FR-A10) |
| `cmd/setting` | sub | One operating setting (FR-C1) |
| `cmd/uv` | sub | `on` / `off` / `auto` |
| `cmd/valve` | sub | `auto` / `closed` / `open_request`, per control mode (FR-V9) |
| `cmd/hydrant` | sub | `on` / `off` — expires per FR-D2 |
| `cmd/away` | sub, retained | Home/away state published by HA (FR-HA1), republished every 10 min |
| `cmd/service` | sub | `ack` (one informational alert), `ack_info_alerts`, `lamp_replaced`, `filter_replaced`, `reset_baseline` |
| `cmd/config` | sub | Validated runtime configuration |
| `homeassistant/device/<device_id>/<group>/config` | pub, retained | HA device Discovery, one message per group of entities, outside the base |

**External subscriptions:** `homeassistant/status`, for HA restarts and FR-HA2, and
`droplet-49B0/state` and `droplet-49B0/health` (FR-FL1). These
replace v0.2's `sub/flow`, which HA would have had to republish.

Payloads are JSON; every Discovery message has the same device entry, so all entities group under one HA device.

### 8.2 Entity conventions

**FR-M1.** Use native HA device classes and units — `pressure`/psi, `current`/A,
`temperature`/°F, `water`/gal with `state_class: total_increasing` — so statistics and the water
dashboard work without templating.

**FR-M2.** Binary sensors for pump running, mains present, UV ready, valve open, unmetered draw,
and each latched fault. Switches for the water system, UV power and the
valve. Selects for operating settings (FR-C1). Buttons for hydrant toggle and service actions.
Numbers for user-adjustable thresholds.

**FR-M3.** Latched safety faults appear in HA as **read-only** — visible, alertable, not
clearable. The clear is physical only.

**FR-M4.** High-rate pressure is not streamed to HA. HA receives the FR-P8 stream; full-rate data
stays on the device, in captures (FR-DX3).

### 8.3 Where the analytics run — D13

The filter model needs a least-squares fit, which Jinja templates can't do. **Proposed:** HA
logs paired (derived flow, interval ΔP) samples during qualifying flow, and the fit runs as a
scheduled pyscript job. Everything on the HA side lives in `mc-home-assistant`: the package
`packages/mc_aqualink_package.yaml` and the pyscript job. Changes to the share follow that
repository's sync-and-commit rule. This keeps the model iterable without touching firmware,
which matters because the model's constants will be refined over the first year of data.

---

## 9. Local UI

The panel is in a closet behind a smoked door and is rarely used, so it's built to be read at a glance.
HA is the main interface. Screens are drawn in
[`img/panel-proposal.svg`](./img/panel-proposal.svg).

**FR-UI1. Overview and pages.** The overview has a banner with the overall state or the countdown in
force, and a tile each for UV, valve, pump and pressure. Every tile has an icon and a word, so
nothing depends on color alone. The status light, a small LED by the reset switch, follows the banner:

| Color | Meaning |
|---|---|
| Green | Water on with no alerts; pump running |
| Amber | Warning, or waiting |
| Red | Safety fault or alarm |
| Gray | Off on purpose, closed or idle |
| Blue | UV on and ready |
| Teal | Valve powered open |

Button A steps through four more pages: alerts, sensors, temperature, and device. The panel has no settings pages.

The temperature page has a line each for the tank, UV chamber and pipe air, in °F. A probe with no valid reading (FR-T2)
never shows a number: it says "probe open", "probe shorted" or "no reading" in amber, or `--` while the average fills.
With the `temperature` feature `off`, all three say "off".

**FR-UI2.** A new fault, or a new alert during one, brings back the overview, which names it. So does 60 s
without a press. Buzzer configurable, default off; on for this unit (Jeff, 2026-12-22). A press silences it until the next alert.

**FR-UI3. Physical fault clear.** Button C clears latched safety faults and acknowledges other
alerts. It's offered only when there's something to clear, names it, and needs a second press. It's
the only way to clear a safety fault (FR-UV6). An alert that arrives before the second press cancels the
clear, and log-only alerts are left alone.

**FR-UI4. Panel control.** Button B opens control, which works with the network down. In `auto` it offers the
water system; in `manual`, UV and the valve separately. The selected item is marked. A confirm screen
shows the present and new state, and cancels after 5 s.
- **Turning UV or the system off** says "Close ball valve first". Once the valve has opened after an off, the
  overview says "Open the ball valve" for 5 minutes, or until the Droplet shows flow, if `droplet` is `on`.
- **During an off countdown,** B offers "Off now, no test": the valve closes and UV turns off at once.
- **A new safety latch closes the control screen,** so a press meant for it can't clear the fault. Control can be
  opened again under a latch, because UV must be possible to turn off then.
- **In `auto`, control also offers the valve** if UV is on and the valve was closed by itself. The system
  control could reopen it only by turning UV off first.
- **Panel lock** (FR-A10) is always the last item, and takes one confirmed press to set or remove. A yellow padlock shows on
  every page while it's on. Its confirm screen goes by the valve's relay: "Water stays ON", "Water still ON" while an
  off or a close counts down, "Water can come ON" while the system starts, or "UV stays ON" with the valve shut. After an off or a valve close at the
  panel, the overview says "Plumbing work? Lock first" through the countdown and for 5 minutes, or until it's locked.
- **A refused action** shows why on the overview.

---

## 10. Configuration, calibration, commissioning

**FR-C1.** All thresholds, intervals, and calibration constants in NVS with compile-time defaults,
and viewable in HA or the console. Thresholds and intervals are settable over MQTT (contract §4.6).
- **Operating settings** (D40) are set from HA or the console, one at a time and confirm-guarded:
  `control_mode`, `uv_reset`, `valve_reset`, the feature settings (FR-C8), spare enables (FR-A9, FR-DI4) and
  each informational alert's log-only setting. None can bypass the interlock, clear a latch or remove the
  panel lock.
- **Console only** (FR-DX6): calibration constants, the device ID, network and broker credentials, passwords,
  Modbus commissioning and the bench data reset.

**FR-C2.** Config schema versioned, with defined migration or reset-with-warning on mismatch. If flash gives a read
error, the defaults apply with the same warning, and the stored settings stay for the next boot unless one is changed first.

**FR-C3. Pressure calibration.** Two-point offset and span per channel against a reference
gauge. Two points are enough for the Waveshare: BN-06 left at most 0.16 psi of error across
0.5–4.4 V. Structure the calibration table to support multiple points anyway.

**FR-C4. Commissioning sequence.** A guided sequence that records:
- Clean-filter `K` and the exponent `n`, by stepping flow rates.
- Nominal pump running current and start-transient profile.
- Baseline tank drawdown.
- Baseline away-state pressure decay.
- Input dropout voltages (FR-DI2).
- A Droplet container test (FR-C6).

The console command `commission pump|drawdown|decay` says what has been recorded, and with `start confirm` it's recorded afresh.
- **`pump` and `decay`** clear their baselines, which are then learned as usual (FR-WP3, FR-D5).
- **`drawdown`** (FR-HA9) is Droplet's volume from the next pump stop to the next start, with the first and last intervals counted
  by their share. An unknown state, a missed volume, the hydrant toggle or an unmetered draw spoils it, and it waits for the next
  stop. The result is lost at a restart, so note it down.
- **`K` and `n`** wait for Phase 3.

**FR-C5. Firmware update over the air (D11).** OTA is the normal way to update the
installed panel, and it must work before the Phase 1A cutover.
- **Two app slots** (`partitions.csv`). A new image boots on trial and marks itself good only
  after it starts its tasks and reaches the broker. A reset before then boots the last good
  image. Whether the Arduino core's prebuilt bootloader supports rollback is checked on the
  bench; if it doesn't, the build uses one that does.
- **Authenticated.** The upload needs the console password, and the image carries a
  signature that firmware checks before switching slots. ArduinoOTA's password check alone
  isn't enough.
- **Never automatic.** An update ends in a reboot. With FR-A8's defaults UV stays on and the
  valve closes for about 30–40 s. The new image must read the old one's saved record, or every
  relay goes off; then in `manual` mode the house has no water until UV is turned on and the
  valve requested. So updates are started by a person.
- **Fallback: USB.** If OTA or WiFi fails, the StamPLC's USB port is reachable in the production
  enclosure without taking the panel down (D35). Connecting it can reset the chip, which turns
  both relays off (FR-A8), so the house may lose water until UV is ready again.

**FR-C6. Droplet accuracy.** Draw a measured volume, 5 gal or more, from one downstream
fixture with nothing else running, and compare it with the sum of the MQTT `volume` deltas.
Repeat at a low and a high flow rate. This also settles whether the Droplet app's
calibration applies to the MQTT stream (RISK-5). Set the FR-FL4 deadband from the idle noise
recorded overnight.

**FR-C7. Temperature calibration.** Check each probe in an ice bath and at one warm point
against a reference thermometer, and store the effective resistance and offset per channel. The ice bath sets the
resistance and the warm point sets the offset. Then solve the resistance again with that offset.
Repeat after replacing a probe or the Waveshare.

**FR-C8. Feature activation (D34).** Five features each have a persisted setting: `pressure`,
`pump` (the CT), `mains`, `droplet` and `temperature`. Valve, UV and pump on/off from DI 4 are
always active.

| Setting | Measures and publishes | Alerts | Acts |
|---|---|---|---|
| `off` (default) | No | No | No |
| `observe` | Yes | Listed as log-only, never notified | No |
| `on` | Yes | Yes, except those still log-only until Phase 3 | `mains` only: the mains-loss shutdown (FR-PW4) |

- **Set from HA or the service console,** confirm-guarded (FR-C1), and reported in `state/health`. A missing or unreadable setting is `off`.
- **The interlock doesn't depend on them.** No feature's data reaches it, except the mains-loss
  shutdown with `mains` at `on`.
- **A rule that uses several features** runs when all of them are at least `observe`, and
  notifies only when all of them are `on`, unless its requirement names a fallback (FR-P7 without
  Droplet, FR-P9 without `pump`).
- **Log-only is also a setting per alert,** for informational alerts only, so Phase 3 turns
  analytics alerts on without new firmware. A safety alert can't be made log-only.

**FR-C9. Bench data reset.** One confirm-guarded console command clears what the device learned
or counted on the bench: pressure and temperature calibration, auto-zero offsets, pump baselines
and counters, decay baselines, ride-through history, the latest interlock test, and lamp hours, starts and
date. It's run
once before installation. It keeps thresholds, credentials, the device ID, the CT gain (the same CT and Waveshare
are installed), the feature settings, captures and the event and log rings, and it **never clears a latched safety fault** (FR-A6).

---

## 11. Development and diagnostics

**FR-DX1.** Simulation mode injecting synthetic pressure, pump and Droplet signals, so control
logic and fault latching can be exercised without water.
**FR-DX2.** Raw diagnostic output — Modbus register values, computed volts, ratiometric ratio,
sample freshness — over the service console (FR-DX6) and a gated MQTT topic.
**FR-DX3.** High-rate capture to the flash `storage` partition on command, bounded window
(default 5 min), for offline analysis of pump cycles, start transients, and water hammer.
Captures download over WiFi. The partition holds several 5-minute captures at 25 Hz, and at
least one at the Phase 3 fast-path rate.
- **Console:** `capture start [<seconds>]` (5 to 1800), `stop`, `list`, `get <id>` and `delete <id>|all confirm`.
- **It records** each good Waveshare read: the time and all 8 inputs in mV. A dropped frame is counted and leaves a gap.
- **One at a time,** while `pressure`, `pump` or `temperature` isn't `off`. A start is refused if the whole window doesn't fit.
  Nothing old is overwritten, and there are at most 16.
- **A power cut** keeps all but about the last second. A planned restart ends the capture and saves it.
- **Flash work waits for the interlock test** (FR-UV9), so it can't hold up Relay 1 then. Otherwise a capture erases a sector about
  every 8 s, which stops both cores for about 45 ms.
**FR-DX4.** Host-side unit tests via PlatformIO native for the pure-logic modules: the
interlock state machine (including FR-UV8 and FR-V8), cycle analytics, diagnostic rules, and
Droplet derivation. The `env:native` seam follows GateLink's pattern.
**FR-DX5.** Structured logging with runtime-adjustable verbosity. A log ring in the
`storage` partition keeps recent lines across reboots and WiFi loss, readable from the
console. It holds 256 KB, about 2,500 lines, at info level and above; debug and trace go only to
the live stream.
**FR-DX6. Service console without USB.** The serial console's functions — log stream, log
level, raw diagnostics, `control_mode`, calibration (FR-C3), device ID, broker credentials,
and reading the log and event rings — are available on a **TCP console on the LAN**. It's
password-protected, takes one session at a time, and is separate from MQTT, so HA can't drive
it. When WiFi is down, the same commands work over USB serial, which stays reachable in the
production enclosure (D35).
- **BLE console** (fallback, for when WiFi is down). A UART-style serial service, reachable
  from a phone terminal app. It's on only after a panel button turns it on, and it turns off
  by itself after a timeout (default 15 min). Pairing uses a passkey shown on the panel, so
  it needs someone standing there. Keeping BLE off otherwise saves its RAM and leaves the
  radio to WiFi.

Changes that can't be undone at a glance (`control_mode`, `uv_reset`, `valve_reset`,
calibration, credentials) are
confirm-guarded as at the panel. **No console can clear a latched safety fault** (FR-A6): that
stays the panel button alone.

**FR-DX7. Memory reporting.** Publish free heap, its lowest value since boot and the largest free
block in `state/health`, and show every task's lowest free stack on the console. A slow leak or
fragmentation is then visible in HA's history, during the soak and in service.

---

## 12. Phasing

**The valve goes first (D28).** The motorized valve, with the Viqua contact in series, is the
only fail-safe between a failed UV lamp or controller and the house; the manual valves
in series, including the ball valve just downstream, don't act on their own. Pressure, pump, and flow are information only. The
existing Z-Wave and Indigo system keeps running and is retired in stages as AquaLink takes
over each part. Task-level detail is in the [implementation plan](./Implementation-plan.md).

**The firmware is finished first (D34).** One image holds every feature through Phase 2. It's
tested and then soaked on the bench for at least 72 hours, and that same image is installed. Every
connection through Phase 2 is made at cutover, because the old controllers have to come out to
make room for the enclosure. Phases 1A, 1B and 2 then activate features through FR-C8. They
still need site work that no bench can do: calibration, pump thresholds and baselines.

### Phase 0 — Setup
- PRD agreed.
- **In hand:** StamPLC, StamPLC AC, Waveshare (B) plus a spare, terminal blocks, branch fuse,
  enclosure, CCT40-203, thermistor probes, 1 A slow-blow fuses, and a spare MIPAN for bench work.
- **Installed and staying in place:** both MIPANs (on the Mimo2+ today), the Hawkeye H800
  pump current switch (on the Zen17 today), the valve (two
  years in service), the Viqua D4+, and the Droplet (integrated in HA). HA production server
  and MCP access are in place.
- The panel is built and running on the bench.
- Repo scaffolded with the GateLink board layer copied in.

### Full build — before cutover
- Pressure, pump, power, Droplet, leak detection, temperature, capture and feature activation
  firmware, all in one image
- Full-build bench test, including the interlock faults again with every feature `on`
- Release soak on the bench: at least 72 hours on one frozen image, with UV on, the valve open most
  of the time, and valve, pump and mains activity driven by HA with nobody present. Any firmware
  change before installation restarts it
- Bench data reset (FR-C9)

**Exit:** the soak passes with no unexplained reset, false latch or downward trend in free heap.

### Phase 1A — Valve and UV cutover (critical path)
- Viqua AC power control through the AC module relay, held through a warm reset (FR-A8)
- Valve control with the reversed-order series interlock, and minimum open and closed times
  (FR-V6, FR-V10)
- 12 V valve sense, valve circuit fault, and valve-branch sense
- Independent Viqua NC sense, the latched UV fault (§5.4), and UV sense plausibility
  (FR-UV8). These are new, and they're why Phase 1A is already better than today
- Pump on/off from the Hawkeye H800 legacy current switch on DI 4
- Local panel display, shutdown/enable, physical fault clear
- MQTT and HA Discovery for the valve, UV, pump on/off and health; home/away from HA
- Control mode set to `auto` once the cutover checks pass (D39)
- P1 and P2 rewired to the Waveshare and Grove 5 V, the CCT40-203 on the pump feed, the
  mains-sense adapter on DI 3, and the thermistor divider resistors fitted
- `pressure`, `pump`, `mains` and `droplet` at `observe`; `temperature` at `off`
- Before cutover: input dropout tests (FR-DI2), relay state through reset (RISK-8), valve
  current measured on the existing installation (Q4, done: 0.692 A), the valve
  branch and interlock on the bench with a switch as the Viqua contact (BN-04), and the §6.2 bench steps with
  the spare MIPAN

**Exit:** Zen17, Z-Wave switch and Mimo2+ removed together, which frees the space for the
enclosure. Every Indigo script for this subsystem disabled. At least two weeks of stable
running. **There's no low-pressure alert until Phase 1B**; that's accepted, since pressure
data drives only that alert today.

### Phase 1B — Pressure bring-up
- Calibration against a reference gauge in place, then `pressure` to `on`
- Low-pressure cutoff warning and alarm restored

**Exit:** pressures match the reference gauge, and the low-pressure alert is live in HA.

### Phase 2 — New sensing, observation only
Nothing is installed or flashed, except the temperature probes. Features go to `on` one at a
time: `pump`, then `droplet`, then `mains`.
- CCT40-203 on AI4 at 0–10 V, with start-transient capture and the CT plausibility check
  (FR-WP11)
- Mains sense and ride-through timing
- Water temperature probes fitted, and freeze alert (§5.11). Independent of the rest of
  Phase 2, and the freeze alert is live as soon as `temperature` is `on`
- Droplet subscription, unmetered-draw state, and hydrant toggle
- Droplet container test (FR-C6)
- Analytics running in **log-only mode** — computed and trended, no alerting

**Exit:** at least one full filter cycle (~6 months) of paired flow and ΔP data, a range of
household draws, and several pump start profiles.

### Phase 3 — Analytics enabled
- Filter fouling model with thresholds tuned to accumulated data
- Tank drawdown trending
- Leak detection alerting enabled
- Control box degradation alerting
- Optional: fast pump-current path (§6.4), energy meter (Option B), UPS telemetry via NUT, OTA,
  WellLink correlation

**FR-MG1.** A documented rollback exists: the original wiring (Zen17, Z-Wave switch, Viqua
contact in series) can be restored with hand tools and no firmware. It's written down before
Phase 1 cutover. Once Indigo is retired, rollback restores the wiring only, and alerting is
lost until AquaLink is back.

---

## 13. Proposed bill of materials

Prices are indicative only. Items marked **verify** have open selection criteria.

### 13.1 Controller and I/O

| Item | Purpose | Notes |
|---|---|---|
| M5Stack StamPLC (K141) | Main controller | 8 DI, 4 relays, RS485, display, DIN, 6–36 V |
| M5Stack StamPLC AC (A160) | Controller supply and Viqua AC relay | 100–240 VAC in, 12 V / 1 A out, 1× NO 10 A / 240 VAC |
| Waveshare Modbus RTU Analog Input 8CH **(B)** ×2 | P1, P2, rail ref, pump current; one spare | About $25 each. **Verify the SKU is the (B) / 0–10 V version** |
| DIN terminal blocks, assorted | All field terminations | Sized per §6.5 |
| DIN rail + enclosure | Panel | Adjacent to existing Viqua/valve wiring |
| RS485 termination resistors | Bus integrity | 120 Ω at physical ends |
| Valve-branch fuse holder and fuses | Valve branch (§6.5) | DIN, 1 A slow-blow (D31); 1 A fitted 2026-12-28 |
| Grove-to-screw-terminal adapter | Transducer 5 V (§6.5) | Power pins only |
| PWR-485 3.96 mm connector | RS485 A/B and Waveshare power (§6.3) | Fitted 2026-12-18 |
| *(Fallback)* RC filter parts | Transducer 5 V | 10 Ω, 100 µF, 100 nF. Only if bench step 6 calls for it |
| *(Fallback)* 12 V → 5 V linear regulator, DIN carrier | Transducer 5 V | Only if bench step 6 calls for it |
| Spare Honeywell MIPAN2XX100PSAAX | Bench transducer, then installed spare | In hand, on the bench. Lets §6.2 steps 4 and 6 run there (D28) |
| Input buffer parts, if needed | FR-DI2 outcome | BSS138/2N7002, 1 kΩ, 100 kΩ per channel, plus a small 24 V supply |
| 10 kΩ NTC probes, waterproof, insulated ×3, plus a spare | Tank, UV chamber and pipe-air temperature (§5.11) | In hand 2026-12-24: generic 10 kΩ, β 3950, 5 × 25 mm stainless can, 2 m leads, box label X004L9VZ4R. No datasheet, so the tolerance is unknown and FR-C7 calibrates each one. Fitted after Phase 1B (DP-08). Thermistors, not thermocouples, which the Waveshare can't read |
| 10 kΩ 1 % resistors ×3, measured | Thermistor dividers, R2 (§6.2) | In hand. On the input board, fitted on the bench (BN-09) |
| 1 kΩ 1 % resistors ×3, measured | Thermistor dividers, R1 (§6.2) | On the input board. Protects the transducer rail |
| 100 nF X7R ceramic capacitors ×3, 16 V or more | Thermistor inputs, C1 (§6.2) | On the input board, close to the AIN terminals |
| *(Fallback)* 10 µF X7R ceramic capacitors ×3, 16 V or more | Thermistor inputs, C2 (§6.2) | Only if the bench shows noise. Not electrolytic |
| Thermistor input board, with screw terminals | Holds the three dividers (§6.2) | To build |

### 13.2 Pump monitoring

| Item | Purpose | Notes |
|---|---|---|
| Dwyer CCT40-203 | Pump current, Phase 2 | 0–10 V, self-powered, 10/20/50 A (set to 20 A). In hand, solid-core. **Verify** 250 ms response on Dwyer's datasheet |
| *(Phase 3 option)* Raw CT, 30 A / 1 V, and a conditioning carrier | Fast transient path | Needs GPIO.EXT, which the 120 V breaker blocks in the panel layout (§6.4) |
| *(Deferred)* Eastron SDM120CTM or SDM630MCT-ETL | Energy, power factor, kWh | Option B, §6.4. SDM630MCT-ETL is ETL listed and handles 1p3w |
| *(Deferred alt.)* IAMMETER WEM3080T | US split-phase energy meter | Modbus RTU plus its own HA integration |

### 13.3 Flow

| Item | Purpose | Notes |
|---|---|---|
| Droplet (Hydrific / LIXIL) | Whole-house flow and volume | **Installed.** MQTT device `droplet-49B0` |

### 13.4 Power and sensing

| Item | Purpose | Notes |
|---|---|---|
| 5 V USB or 12 V DC adapter | Mains-present sense on DI 3 | Generator-backed, **non-UPS** receptacle beside the UPS. 5 V passes FR-DI2 (BN-03) |

### 13.5 Retained from existing system

Honeywell MIPAN2XX100PSAAX ×2; U.S. Solid
MSV00039 valve; 12 V, 2 A valve wall supply, on the UPS (D31); Viqua D4+; Liebert PST5 UPS; Square D 9013FSG2M4; Amtrol WX-202; Droplet.

### 13.6 Removed

Zooz Zen17 and Z-Wave switch (repurposed elsewhere); Mimo2+ ADC role; pump current switch
(retained on DI 4 through commissioning, then freed); 24 V supply for the analog module (the
Waveshare runs on 12 V); the dedicated 5 V transducer supply (D22).

---

## 14. Decisions

| # | Decision | Status |
|---|---|---|
| D1 | Project name | **Closed** — AquaLink. WellLink is an LRAN node (§1.1) |
| D2 | Platform | **Closed** — StamPLC, reconfirmed 2026-12-04. Opta RS485 + Waveshare is the fallback if RISK-7, RISK-8 or RISK-9 fails on the bench |
| D3 | Firmware approach | **Closed** — custom C++ / MQTT |
| D4 | Viqua contact sensing | **Closed** — NC to DI 2, reversed wiring order per FR-UV2; NC closed in every not-ready state, confirmed 2026-11-14 |
| D5 | Filter exponent `n` | **Closed** — measured once at commissioning, then fixed; only `K` tracked |
| D6 | Automatic protective action | **Closed** — alert-only, except the mains-loss shutdown and the latched UV/valve faults |
| D7 | Pump sensing | **Closed** — CT + transducer; energy meter deferred. Path per D15 |
| D8 | UPS telemetry | **Closed for v1** — passive ride-through timing; NUT on added hardware deferred |
| D9 | Zen17 / Z-Wave switch | **Closed** — removed and repurposed |
| D10 | Flow measurement | **Closed** — Droplet, clamp-on, installed |
| D11 | OTA | **Closed 2026-12-07** — required before the Phase 1A cutover: authenticated, signature-checked, rollback to the last good image, never automatic (FR-C5). USB is the fallback (D35) |
| D12 | Data retention | **Closed 2026-12-07** — the flash `storage` partition holds the event and log rings and on-demand captures, read over WiFi; HA recorder (31 days) and logbook keep history; external time-series store only if trending demands it |
| D13 | Where the filter fit runs | **Proposed** — scheduled pyscript job in `mc-home-assistant` |
| D14 | Analog module | **Selected** — Waveshare 8CH (B), verified on the bench 2026-12-18 (BN-06) |
| D15 | Pump current path | **Closed 2026-11-14** — phased: CT transducer on AI4 in Phase 2 (part per D23); raw-CT fast path optional in Phase 3 |
| D16 | Viqua AC switching | **Closed 2026-11-14** — StamPLC AC module relay |
| D17 | Valve power | **Superseded by D21** — was: existing 12 V supply, kept separate |
| D18 | Firmware baseline | **Closed 2026-11-14** — copy GateLink's board layer; no dependency on LoRa-RAN |
| D19 | Home/away master | **Closed 2026-11-14** — HA; Indigo retired |
| D20 | Droplet access | **Closed 2026-11-14** — firmware subscribes to Droplet's MQTT topics directly |
| D21 | Valve power | **Superseded by D31** — was: fused branch of the AC module's 12 V; valve-branch sense on DI 5. Fuse set at 750 mA slow-blow 2026-12-06 |
| D22 | Transducer power | **Revised 2026-12-06** — StamPLC Grove 5 V, unfiltered; RC filter, then a linear regulator from 12 V, only if bench step 6 calls for them. **Confirmed 2026-12-18 (BN-06):** neither is needed |
| D23 | Pump current transducer | **Closed 2026-12-04** — Dwyer CCT40-203, 0–10 V, self-powered, 20 A range; not 4–20 mA |
| D24 | MIPAN input range | **Closed 2026-12-04** — Waveshare (B) 0–10 V; resolution isn't limiting (§6.2) |
| D25 | 12 V tap point | **Revised 2026-12-18** — the Waveshare is powered from PWR-485's 12 V and GND pins, behind that port's 2 A fuse, on the same connector as A/B. Was (2026-12-06): the DC power terminal, unfused. The valve branch moved to its own supply (D31) |
| D26 | Valve relay | **Closed 2026-12-06** — Relay 1, NO contact (was Relay 2) |
| D27 | Mains-sense source | **Closed 2026-12-06** — generator-backed, non-UPS receptacle beside the UPS; 5 V USB or 12 V adapter per FR-DI2 |
| D28 | Cutover order | **Closed 2026-12-06** — valve, UV and pump switch first (Phase 1A), removing the Zen17, Z-Wave switch and Mimo2+ together; pressure firmware second (Phase 1B), with no low-pressure alert in between. Installed sensors and valve stay in place; a spare MIPAN serves the bench |
| D29 | microSD card | **Closed 2026-12-07** — none. A sealed-in card adds FAT corruption on power loss, SPI sharing with the LCD and a failure nobody can service, for data the flash partition and HA already hold |
| D30 | MQTT client and broker access | **Closed 2026-12-07** — espMqttClient 1.7.3 (QoS 1); own Mosquitto user, port 1883, no TLS; broker ACL so only HA's user publishes `cmd/*` (contract §1.5) |
| D31 | Valve power | **Closed 2026-12-17** — the valve branch runs from the existing 12 V, 2 A wall supply, on the UPS (the built enclosure has no room for a DIN supply), through a 1 A slow-blow fuse, then Viqua COM → NO → Relay 1 (FR-UV2); its 0 V joins the controller's at EXCON_COM; DI 5 senses it. Reason: DP-01's 0.692 A puts the shared AC module at 94 % before the start-up peak (RISK-12) |
| D32 | Relay state through a warm reset | **Closed 2026-12-19** — configurable per relay (FR-A8). Default: hold UV, close the valve, reopen it after validation. Both off, and both held, stay available as settings in case holding UV or reopening causes trouble. Reason: each UV power cycle shortens lamp life (G9) |
| D33 | Temperature sensing | **Closed 2026-12-19** — three 10 kΩ thermistors on Waveshare AI6–AI8. **Revised 2026-12-20 (D34):** firmware and divider resistors before cutover, probes after Phase 1B (was: all after Phase 1A). No new supply or driver: firmware already polls all eight channels. DS18B20 probes on Grove port C were the alternative |
| D34 | Full firmware build before cutover | **Closed 2026-12-20** — every feature through Phase 2 is built, bench-tested and soaked as one image before installation, then activated in stages with FR-C8. Reason: all wiring through Phase 2 is made on day 1, and the bench allows faults that can't be tried on the live water system. Costs: a later cutover, and more code in the image that first drives the valve (RISK-17). Cutover order (D28) is unchanged |
| D35 | Console when WiFi is down | **Closed 2026-12-20** — USB serial. The port stays reachable in the production enclosure, so the BLE console (FW-20) is dropped, along with its RAM and radio use |
| D36 | Spare relays and inputs | **Closed 2026-12-20** — K2–K4 and DI 6–8 are usable from HA, each enabled locally (FR-A9, FR-DI4), and stay in the production build. Reason: K4 as the Viqua contact, K3 on mains sense and K2 on DI 4 let the soak run unattended, and they leave room for later needs |
| D37 | Everyday control | **Closed 2026-12-22, changed 2026-12-23** — one water-system on/off for HA, panel and console (FR-A10). Off is saved. An explicit panel lock replaces the hold that a panel off set by itself (FW-30). Reason: the box is normally closed and HA is the main control, so nobody remembers why HA is refused or how to undo it |
| D38 | Interlock test | **Closed 2026-12-22, approved by Jeff** — a planned UV-off holds Relay 1 for up to 10 s to see the Viqua contact cut the valve's power (FR-UV9). It keeps the test Jeff makes by hand today, which firmware would otherwise prevent |
| D39 | Control mode once installed | **Closed 2026-12-22** — `auto`, set at cutover. Water returns by itself after a power cut; latches and a saved off still keep it off; the panel lock doesn't (FR-A10). The firmware default stays `manual` |
| D40 | Settings from HA | **Closed 2026-12-22** — operating settings move from local-only to HA and the console (FR-C1), because HA is the main interface and the panel loses its settings pages. HA access stays admin-only |

---

## 15. Risks

| # | Risk | Mitigation |
|---|---|---|
| RISK-1 | ~~The Waveshare's 25 Hz is shared across channels, or returns stale samples~~ | **Retired 2026-12-18 (BN-06):** a ramped channel gave 24.3 new values a second at 25 polls a second. Freshness detection (FR-P1) stays |
| RISK-2 | The current transducer is too slow for start-transient capture | CCT40-203 listed at 250 ms to 90 %; confirm on Dwyer's datasheet; Phase 3 fast path |
| RISK-3 | The latched UV fault causes a water outage during unattended periods | Accepted deliberately (§5.4); mitigated with prompt notification |
| RISK-4 | Droplet's MQTT interface changes, or the product is discontinued | Analytics-only exposure; topic and device ID are configuration; an inline meter is the fallback |
| RISK-5 | Droplet accuracy and drift. Calibration was run around 2026-11-10, and **it's unknown whether it applies to the MQTT stream** | Container test (FR-C6); zero-flow deadband (FR-FL4). Idle noise was unchanged before and after 11-10 (§15.1) |
| RISK-6 | Filter model constants wrong for first ~6 months | Phase 2 runs analytics in log-only mode; no alerting until tuned |
| RISK-7 | ~~12 V opto inputs misread on a low-CTR part~~ | **Retired 2026-12-10 (BN-03):** DI 3 drops out at about 2.45 V, 6–10× LED-current margin at 4.75 V; the 12 V inputs are still on at 5.25 V (GateLink), over 3×. FR-UV8 still catches a stuck "ready" |
| RISK-8 | ~~Relays hold through a CPU reset~~ | **Retired 2026-12-09 (BN-02):** both expanders hold, and FR-A7's write opens both relays about 170–240 ms after a software or panic reset; after a watchdog reset, add the watchdog's timeout |
| RISK-9 | ~~The AC module occupies the bus header GPIO.EXT needs~~ | **Retired 2026-12-09 (BN-01):** the AC module passes GPIO.EXT through. The 120 V breaker blocks it in the panel layout instead (§6.4) |
| RISK-10 | ~~The Waveshare's 0–10 V input loads the CCT40-203's output below its 100 kΩ minimum~~ | **Retired 2026-12-18 (BN-07):** it does, by a fixed 3.4–3.5 % at 1.28 A and 13.70 A. A configurable firmware gain corrects it (FR-WP1) |
| RISK-11 | ~~Ripple on the Grove 5 V degrades pressure readings~~ | **Retired 2026-12-18 (BN-06):** ratio noise is at most 0.125 psi peak-to-peak over 10 minutes, 4× below the publish deadband |
| RISK-12 | Valve inrush on the shared 12 V browns out the controller | **Retired 2026-12-19, by design.** DP-01 measured 0.692 A over 250 ms, 94 % of the AC module with the other loads; the separate valve supply (D31) takes that current off the controller's 12 V |
| RISK-13 | A short on the Waveshare feed trips the AC module and resets the controller; PWR-485's 2 A fuse is above the module's 1 A | Watertight enclosure; internal wiring strapped down; power connections checked for shorts before first live power; the valve closes on power loss (R-LEGACY-2) |
| RISK-14 | ~~The temporary single-pin RS485 connectors work loose~~ | **Retired 2026-12-18:** replaced with the proper 3.96 mm connector. FR-P1's freshness detection still flags a lost bus as all channels stale at once |
| RISK-15 | The valve loses power within about a minute of opening, before its capacitor is charged, and doesn't close fully. A UV fault, power loss or controller reset can all cause it, and the hardware interlock doesn't prevent it | Planned closes wait (FR-V10); an early close raises a warning; the manual ball valve is the backup, and is closed first for a planned shutdown. Present in the existing system too |
| RISK-16 | A held relay stays on with no working firmware behind it, after a hang, a crash loop or a bad saved record | The Viqua contact still closes the valve in hardware; checked record, 10 s validation limit and crash-loop guard (FR-A8), each shown on the bench except the 10 s limit (BN-08, 2026-12-19); either relay can be set back to off |
| RISK-17 | A fault in a monitoring feature resets the controller that drives the valve and UV, since one image now holds everything from day 1 | Features default to `off` and don't feed the interlock (FR-C8); the interlock faults are rerun on the full build (BN-09); 72-hour soak with everything `on` (BN-05), and both passed (2026-12-27 and 2026-12-30); the valve fails closed, and the crash-loop guard turns the relays off (FR-A8) |
| RISK-18 | During the interlock test, a stuck Viqua contact leaves the valve open past an unlit lamp | 10 s maximum, and usually 5 s through FR-UV8; anything protective ends it; a failure latches; the ball valve is closed first when someone is there. A shutdown from HA has nobody to close it. The contact's real drop-out time is measured at cutover |

### 15.1 Droplet drift, 2026-11-03 to 11-14

From HA recorder history: 39,463 `volume` messages. "Idle" means 30 s messages where both
sides of the interval read zero flow.

| Period | Idle noise (1σ per 30 s) | Idle bias, as gal/day | Notes |
|---|---|---|---|
| 11-03 to 11-09 | 11–19 mL | −0.8 to +2.8 | Three days above +2 gal/day |
| 11-10 to 11-14 | 14–23 mL | −1.4 to +1.0 | No day above ±1.4 |

- **Noise is unchanged.** The per-message scatter is the same before and after calibration.
- **Bias may be smaller,** but the difference is within the day-to-day spread of the earlier
  week, so this doesn't confirm an improvement.
- **11-08 had no draws at all, and the day's net volume was −0.1 gal.** That's the cleanest
  measure of drift: over a full day, noise largely cancels.
- **The data can't show whether the calibration reached MQTT.** The ratio of interval volume
  to sampled flow drifts from about 1.0 to 0.7 across the period, but with no step at 11-10,
  and point-sampled flow makes that ratio a poor proxy. FR-C6 settles it.

---

## 16. Third-party components and licenses

AquaLink's own code is MIT ([`LICENSE`](../LICENSE)). Every dependency below is permissive
or LGPL, so MIT fits. Rows marked "pinned", and Unity, were checked against the installed package's
license file; the rest are licensed when the task that adds them pins a version.

| Component | Purpose | License |
|---|---|---|
| GateLink board layer (copied) | StamPLC abstraction | MIT, same author ([`THIRD-PARTY.md`](../firmware/THIRD-PARTY.md)) |
| M5StamPLC 1.2.0 (pinned) | Board support | MIT |
| M5Unified 0.2.20 (pinned) | Display, buttons | MIT |
| M5GFX 0.2.27 (pinned) | Display | MIT; bundles LovyanGFX (FreeBSD), Adafruit GFX fonts (BSD-2), TFT_eSPI fonts (FreeBSD), efont (BSD-3), IPA font (IPA Font License) |
| Unity (PlatformIO test framework) | Host tests only, not in the image | MIT |
| None: AquaLink's own RTU codec (`comms/modbus_rtu.cpp`, FW-10) | RS485 master | MIT (AquaLink's own) |
| espMqttClient 1.7.3 (pinned) | MQTT (D30), the synchronous client | MIT |
| AsyncTCP 3.x (espMqttClient's declared dependency) | Not linked: only the async client uses it, and AquaLink doesn't. The FW-07 build's ELF has none of its symbols | LGPL-3.0 |
| ArduinoJson 7.4.3 (pinned) | Payloads, also in the host tests | MIT |
| ESP-IDF / Arduino-ESP32 (espressif32 6.13.0, pinned) | Framework | ESP-IDF Apache 2.0; Arduino-ESP32 core LGPL 2.1 |

The Arduino-ESP32 core is LGPL 2.1 and links statically into the image. Publishing the
source and build files, as this repository does, lets anyone relink a binary against a
modified core. Anyone who ships binaries without this source should check LGPL §6.

---

## 17. Open questions for v0.6

1. ~~Waveshare refresh behavior and staleness, from the bench (RISK-1).~~ **Answered
   2026-12-18 (BN-06):** 25 Hz on each channel, not shared, with no stale samples.
2. The CCT40-203's response time on Dwyer's own datasheet. ~~Whether the install needs a
   split-core equivalent (D23).~~ **Answered 2026-12-20:** no. The solid core is threaded at
   cutover.
3. ~~The Waveshare's 0–10 V input impedance, against the CCT40-203's 100 kΩ minimum
   (RISK-10).~~
   **Answered 2026-12-18 (BN-07):** it's too low, but costs a fixed 3.4–3.5 % of the CT's
   output, so a firmware gain corrects it.
4. ~~Measured valve inrush and travel current on the shared 12 V, and confirmation of the
   750 mA branch fuse (RISK-12).~~ **Answered 2026-12-17 (DP-01):** 0.692 A maximum over
   250 ms during an open; the true start-up peak wasn't resolved. Too much for the shared
   rail, so the valve gets its own supply (D31) and the fuse goes to 1 A slow-blow. The
   held-open current is still to record.
5. ~~StamPLC AC module stack compatibility with GPIO.EXT (RISK-9).~~ **Answered
   2026-12-09 (BN-01):** compatible; the AC module passes GPIO.EXT through. In the panel
   layout the 120 V breaker blocks the connector, and it isn't needed.
6. ~~Whether the AC module's expander, like the AW9523B, holds its output through a CPU
   reset.~~ **Answered 2026-12-09 (BN-02):** yes, through software, panic, interrupt-watchdog
   and task-watchdog resets. FR-A7's write clears it.
7. Whether Droplet's app calibration applies to MQTT (FR-C6).
8. Baseline drawdown for the WX-202 at 40/60, measured and compared against Amtrol's
   published figure.
9. ~~Whether the Viqua D4+ exposes anything beyond the dry contact worth reading.~~
   **Answered 2026-12-06:** no. Lamp, intensity and error data are on its LCD only.
10. Whether the MIPAN case is tied to its ground pin (§6.5 grounding).
11. ~~Whether to keep the guided away shutdown and return (FR-HA3, FR-HA4).~~ **Answered
    2026-12-06:** kept, and run in HA through the ordinary commands (§4.2).
12. ~~In `manual` control mode, whether UV returns to its commanded state after a reset or
    a mains-loss shutdown ends, or waits for a command like the valve does (FR-V9).~~ **Answered
    2026-12-06:** it waits for a command. **Revised 2026-12-19 (D32):** after a warm reset, UV
    holds and the open request resumes by default (FR-A8). A power loss or a mains-loss
    shutdown still waits.

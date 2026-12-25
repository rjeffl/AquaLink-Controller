# AquaLink — MQTT and module interface contract

**Task:** IF-01
**Implements:** [PRD v0.38](./AquaLink-PRD.md) §8.1, §8.2, FR-M1 to FR-M4, FR-D6, FR-D7
**Consumers:** FW-04 (alert registry), FW-03 (interlock, through the alert interface),
FW-07 and later comms tasks, HA-01 and later HA tasks
**Status:** Accepted, revision 22 (2026-12-25). Later changes are numbered revisions with a
note here.

> **Revision 22.** From PRD v0.38 (bench, 2026-12-25). No topic or field changes.
> - **HA must retain `homeassistant/status`** (§1.5), which isn't its default.

> **Revision 21.** From PRD v0.37 (FW-17). In firmware, not on hardware yet. No topic or field changes.
> - **New key `pump_trend_n`** (§4.6), and revision 20's `unmetered_quiet_s` is in firmware. Each has its HA entity.
> - **`filter_replaced`** (§4.4) works.
> - **Capture and commissioning** (FR-DX3, FR-C4) are console commands. They have no topic.

> **Revision 20.** From PRD v0.36 (FW-15, FW-16). In firmware, not on hardware yet. No topic or field changes.
> - **New key `unmetered_quiet_s`** (§4.6): how long a draw lasts before it alerts at night. In firmware from FW-17.
> - **`auto` to `manual` during a mains-loss shutdown** (§4.0) leaves the UV mode `off`, so UV waits for a command.
> - **`state/power`** (§3.6): when `mains_absent_s` pauses, and what is `null`.
> - **`state/anomaly`** (§3.7): `hydrant` is `null` while `droplet` is `off`, and `away_decay` can be from before a restart.
> - **`cmd/away`** (§4.3) also decides when an unmetered draw alerts, and which decay check runs.
> - **`reset_baseline`** (§4.4) works for `away_decay`, and **`cmd/hydrant`** (§4.5) works while `droplet` isn't `off`.

> **Revision 19.** From PRD v0.35 (FW-13, FW-14, FW-24). In firmware, not on hardware yet. No topic or field changes.
> - **`reset_baseline`** (§4.4) works for `pump_start`, `pump_current` and `dp_offset`. `away_decay` is still
>   `rejected` until FW-16, and `filter_replaced` until FW-17.
> - **`state/pump`** (§3.4): when each count and rolling figure is `null`, and "today" is US Eastern.
> - **`interval`** (§3.5): `flow_gpm` has no deadband and can be negative, and `seq` can skip.
> - **Console-only settings** (§1.5, §4.6): the Droplet's topic prefix and the CT gain.
> - **Temperature alerts** (§5.4): their delays and hysteresis.

> **Revision 18.** From FW-33, the groundwork for FW-13 to FW-17 and FW-24. Not on hardware yet.
> - **Discovery is one message per group of entities** (§6.1), at `homeassistant/device/<device_id>/<group>/config`,
>   instead of one message for the whole device. Each stays under 16 KB. Every `uniq_id` is unchanged. The
>   ACL (§1.5) needs one more line, and it must be live before this firmware runs. §6.1a has the move and the way back.
> - **Revision 10's leftovers are in firmware:** `freeze_risk`, `uv_chamber_hot` and `temp_probe` in the catalog, and the
>   key `uv_chamber_high_f`. Nothing raises them until FW-24.
> - **The rest of §6.2's entities are in Discovery,** each offered only while its feature isn't `off`. Until
>   the feature's task ships they read unknown, and the buttons are `rejected` with `unknown_value`.
> - **Booleans that nothing measures yet are `null`:** `ct_valid` (§3.4), `mains_loss_shutdown` (§3.6), `hydrant` and
>   `droplet.fresh` (§3.7). So are the counts and totals.
> - **`state/pump`** has its phase 2 fields only while `pump` isn't `off` (§4.0a).
> - **`state/anomaly`** is published while `pressure` or `droplet` isn't `off`.
> - **`modbus_comm` and `transducer_rail`** (§5.4) are raised for any feature that §5.4 lists for them, not from
>   `pressure` alone.

> **Revision 17.** From PRD v0.33 (FW-32). In firmware, on the bench since 2026-12-24. No topic or payload changes.
> - **`save_failed`** (§5.4) resolves once neither record has three failures in a row, and notifies again when its
>   `reason` changes.
> - **`config_reset`** (§5.4) also covers settings that flash couldn't read.
> - **All five safety alerts at once,** with no raised time, can mean that flash couldn't read the latches (FR-UV7).

> **Revision 16.** From PRD v0.31 (FW-31). In firmware, on the bench since 2026-12-24.
> - **`save_failed`** (§5.4) also covers a safety latch, or a panel clear, that couldn't be saved. Its `reason` says
>   which. No topic or payload changes.

> **Revision 15.** From PRD v0.30 (FW-30), the panel lock. In firmware. Passed on the bench,
> 2026-12-23 and 2026-12-24.
> - **`state/system`** (§3.13): `locked` (boolean) replaces `panel_hold`.
> - **The reason `panel_locked`** replaces `panel_hold` (§4.1, §4.2, §4.2b, §4.7). It applies only while the panel is
>   locked. An off at the panel no longer stops HA from turning things on.
> - **`closed_reason`** (§3.3) loses `panel_shutdown`: a valve closed at the panel reads `command`. UV's
>   `off_reason` keeps it, for a UV-off made at the panel.
> - **After an unreadable modes record** the system starts off and unlocked, with `config_reset`. So it does after a
>   missing one, if the unit has saved anything else.
> - **New alert `save_failed`** (§5.4): the on/off or the panel lock couldn't be saved.
> - **§4.0's table** no longer says that a panel shutdown holds UV off in `auto`.
> - The last three are from the review and haven't run on hardware.

> **Revision 14.** From PRD v0.27 (FW-27). All are in firmware, and passed on the bench on 2026-12-22.
> - **Water-system control** (FR-A10): `cmd/system` (§4.2b) and `state/system` (§3.13), with a switch.
> - **Panel hold:** what's turned off at the panel is `rejected` with `panel_hold` when HA or the console
>   turns it on. It was `deferred` with `panel_shutdown`.
> - **Interlock test** (FR-UV9): `state/system.interlock_test`, the config key `interlock_test_s`, and the
>   safety alert `interlock_fault`.
> - **Operating settings over MQTT** (FR-C1): `cmd/setting` (§4.6a), which replaces the local-only rule in
>   §3.12, §4.0, §4.0a and §5.1.
> - **`off_reason` and `closed_reason`:** a valve close that belongs to a planned UV-off reports `command` or
>   `panel_shutdown`, not `no_request`.
> - **Settled while building it:** `interlock_fault` joins the values of `closed_reason`, and a panel hold
>   comes before all of them (§3.3). A valve close during the test is `deferred` with `interlock_test`
>   (§4.2). With UV off by command in `auto`, `closed_reason` is `command`, not `uv_not_ready`.
> - **After an unreadable modes record** the system is held as if turned off at the panel.

> **Revision 13.** From FW-12 (pressure integration). All are in firmware.
> - **`state/pressure`** (§3.5) and its entities ship. Its numbers have a stated resolution, and
>   `dp_offset_psi` is `null` until the first auto-zero.
> - **`state/anomaly`** (§3.7) ships with `low_pressure` only. Neither topic is published while
>   `pressure` is `off`.
> - **`modbus_comm` and `transducer_rail`** (§5.4) are raised only from the `pressure` feature until
>   `pump` (FW-14) and `temperature` (FW-24) have code that reads the module.

> **Revision 12.** From FW-09 (pressure pipeline). FW-12 publishes the pressure topic:
> - **Four new config keys** (§4.6): `p_stable_band_psi`, `p_autozero_max_psi`, `lp_hold_s` and
>   `ai_frozen_s`. Their defaults are the limits FW-09 first had fixed in code.
> - **`calibrated`** joins `p1` and `p2` in `state/pressure` (§3.5). Until a channel is calibrated
>   its numbers use the nominal transfer instead of being `null`.
> - **`slope_psi_s`** is `null` until half the window has been seen.
> - **One alert per cause** (§5.4): `pressure_sensor_p1` and `pressure_sensor_p2` are raised for
>   the sensor's own fault. A rail or Modbus fault also makes the channel invalid, but raises
>   only `transducer_rail` or `modbus_comm`. `modbus_comm` also covers a module that answers with
>   unchanging readings.

> **Revision 11.** From PRD v0.25. The first four parts are FW-25; the spare I/O is FW-26. All are in
> firmware.
> - **Feature settings** (FR-C8, §4.0a): `pressure`, `pump`, `mains`, `droplet` and
>   `temperature`, each `off`, `observe` or `on`. Local settings, reported in
>   `state/health.features`. Discovery offers a feature's entities only while it isn't `off`
>   (§6.1). §5.4 says which features each alert needs.
> - **Log-only is a saved setting per info alert** (FR-C8, §5.1), local like the features.
> - **Memory** (FR-DX7): `state/health.memory`, with three diagnostic sensors.
> - **`cmd/config` and `state/config`** (§3.8, §4.6) are in firmware. The schema is now checked
>   before the values (§4.7), an empty `values` is `malformed`, and the reason names the key at
>   fault. `state/health` and `state/config` may be up to 2048 bytes (§1.2).
> - **Spare relays and inputs** (FR-A9, FR-DI4, FW-26): `state/spare` (§3.12), `cmd/relay2` to
>   `cmd/relay4` (§4.2a), their entities, and the code `disabled`. No topic names Relay 1 or the
>   AC relay.
> - **Correction:** §4.0 said USB can't be reached once the panel is mounted. It can (D35).

> **Revision 10.** From PRD v0.22. The plan task is named for each; FW-22's and
> FW-23's parts are in firmware, FW-24's isn't yet.
> - **Warm resets** (FR-A8, FW-23): `state/health.reset` reports the two local settings and what
>   the last boot did. In `manual`, UV power and an open request that were in force now carry on
>   after a warm reset by default (§4.0), which revises the 2026-12-06 decision.
> - **Valve minimum open time** (FR-V10, FW-22): config key `valve_min_open_s`,
>   `state/valve.pending` and `pending_s`, and the `valve_close_unconfirmed` alert. A planned
>   close or UV-off inside that time is `deferred`.
> - **Temperatures** (§5.11, FW-24): the `state/temperature` topic, its entities, the key
>   `uv_chamber_high_f`, and the alerts `freeze_risk`, `temp_probe` and `uv_chamber_hot`.
>   `freeze_risk` replaces `enclosure_freeze`, which never shipped; that ID isn't reused.

> **Revision 9.** From FW-11 (FR-A2): **`event/outage`** (§3.11) summarizes what happened
> while the broker was out of reach, once per reconnect, with a `last_outage` Discovery
> sensor. The ACL already allows it.
>
> **Revision 8.** From HA-01 (broker access, §1.5):
> - **The broker user is `aqualink_mqtt_user`**, the login that already existed on the
>   Mosquitto app, not `aqualink`. The client ID stays `device_id`.
> - **HA's user can't be narrowed.** The Mosquitto app requires its internal `homeassistant`
>   and `addons` users to have `readwrite #`, so the ACL's HA row grants that. The ACL still
>   keeps AquaLink from publishing a command and every other client off `aqualink/#`.
>
> **Revision 7.** From FW-10: `diag/raw` (§3.10) defines its fields. `sample_age_ms` is
> the age of the stalest new sample on AI1–AI3, `modbus_errors` counts failed reads since
> boot, and numbers are `null` before the first good read.
>
> **Revision 6.** From FW-21 (lamp hours and age):
> - **`lamp_starts`** joins `state/uv` (§3.2) with a Discovery sensor: relay off-to-on
>   transitions since the last `lamp_replaced`. Each power cycle shortens lamp life.
> - **`lamp_d` and `lamp_replaced_ts` with the wall clock unknown** (§3.2). `lamp_d` keeps
>   counting on monotonic time. `lamp_replaced_ts` is `null` until the wall clock is known,
>   then back-dated to the moment of the replacement. Before any `lamp_replaced`, `lamp_d`
>   counts from first boot and `lamp_replaced_ts` stays `null`.
>
> **Revision 5.** "UPS shed" is renamed the **mains-loss shutdown** (PRD v0.11, FR-PW4). Nothing
> has shipped, so there's no compatibility alias:
> - `off_reason` and `closed_reason`: `ups_shed` → `mains_loss`.
> - `state/power`: `shed` → `mains_loss_shutdown`; `last_ride_through_end`: `shed` →
>   `shutdown`.
> - Alert and Discovery entity `ups_shed` → `mains_loss_shutdown`.
> - Config key `shed_delay_s` → `mains_loss_delay_s`.
>
> **Revision 4.** From FW-04 (alert registry):
> - **Roll-up wording** (§5.3). An alarm sets `fault` while it is unacked, active or not. An
>   acked alarm that is still active sets `attention`. Revision 3 said "active or unacked",
>   which contradicted the `attention` rule.
> - **§5.5 is now code**: `firmware/src/logic/alerts.h`. The record adds `last_uptime_s`
>   internally for ordering; the wire record is unchanged. A record's `severity` is the
>   highest raised into it.

> **Revision 3.** The open items are closed, and the contract is accepted as v1:
> - **MQTT client is espMqttClient 1.7.3** (§1.5). PubSubClient publishes at QoS 0 only, and
>   §1.4 needs QoS 1. GateLink's bridge made the same switch.
> - **Broker access** (§1.5): AquaLink has its own Mosquitto user on port 1883 with no TLS,
>   and an ACL limits what each user can read and write. Only HA's user can publish to
>   `cmd/*`.
> - **The §4.6 ranges are frozen** as v1. Bench and site results change them only through a
>   numbered revision.
> - **Storage and local access follow IF-02.** The outage buffer goes to the store IF-02
>   chooses, not necessarily SD. `control_mode` and the other local settings are set from
>   the panel or IF-02's local access path. The serial console is the bench path.
>
> **Revision 2.** From the first review:
> - **Control mode** (§4.0). A `control_mode` setting, default `manual`, stops firmware from
>   opening the valve or powering UV on its own. Only the panel or serial console changes it.
> - **Valve state is `open`, `closed` or `fault`.** The valve has no position feedback, so
>   `opening`, `closing` and `valve_travel_s` are gone.
> - **Pump health metrics** (§3.4): surge peak and duration per start, steady current and its
>   deviation per cycle, learned baselines, and a reserved `ext` object for later metrics.
> - **The Viqua D4+ gives one dry contact and nothing else** (§3.2). Lamp data is
>   AquaLink's own count. `lamp_replaced_ts` is added; filter dates stay in HA (§3.2, §4.4).
> - **Manual recovery:** after a reboot or a mains-loss shutdown, UV and the valve both wait for a
  command (§4.0).
- **Guided away shutdown and return stay, in HA** (§7). HA runs them as scripts through
  `cmd/uv` and `cmd/valve`. Firmware has no sequence of its own, so `away_shutdown` is gone
  from the reason enums. Firmware keeps what's time-critical or safety-related.

This document is the wire format between AquaLink firmware and Home Assistant, and the alert
interface between firmware modules. The PRD says *what* each topic carries; this document
says *exactly how*. Where the two disagree, fix the PRD.

**Phase tags.** Every topic, field, command, alert and entity carries the phase that first
needs it: **1A**, **1B**, **2** or **3**. FW-07 and HA-01 build the 1A rows only. Later
phases add rows without changing 1A rows.

---

## 1. Conventions

### 1.1 Topics and device ID

- **Base:** `aqualink/<device_id>/`. Every topic below is relative to it unless it starts
  with `homeassistant/` or `droplet-`.
- **`device_id`** is a configured string in NVS, default `aqualink`, matching
  `^[a-z0-9_-]{1,32}$`. It isn't derived from the MAC, so a replacement StamPLC keeps every
  topic and entity. The installed unit uses the default unless a second unit ever exists.
- Topic names are lowercase snake_case.

### 1.2 Payloads

- **Availability** (`status`) is a bare string: `online` or `offline`.
- **Single-value commands** (`cmd/uv`, `cmd/valve`, `cmd/hydrant`) are bare lowercase
  strings, so HA switch, select and button entities send them without templates.
- **Everything else is a JSON object**, UTF-8, at most 1024 bytes for state (`state/health`
  and `state/config`: 2048) and 512 bytes for commands (`cmd/config`: 1024).
- **Every state and event payload** carries:

  | Field | Type | Meaning |
  |---|---|---|
  | `ts` | string or `null` | Wall-clock time of the payload, ISO 8601 UTC with `Z`, second resolution. `null` until the RTC or NTP has given a valid time |
  | `uptime_s` | integer | Monotonic seconds since boot (§7.4). Always present |

- **Unknown or invalid values are `null`**, never omitted and never a sentinel such as
  `-1`. A field listed for a phase is present in every payload from that phase on.
- **Booleans** are JSON `true` / `false`. **Enums** are lowercase snake_case strings.
- **Unknown fields are ignored** by every reader, so new fields never break an old consumer.

### 1.3 Units on the wire

| Quantity | Unit | Field suffix | HA device class (FR-M1) |
|---|---|---|---|
| Pressure | psi | `_psi` | `pressure` |
| Pressure rate | psi/s or psi/min | `_psi_s`, `_psi_min` | — |
| Current | A | `_a` | `current` |
| Voltage | V | `_v` | `voltage` |
| Temperature | °F | `_f` | `temperature` |
| Duration | s (integer) unless named | `_s`, `_ms`, `_h`, `_d` | `duration` |
| Flow | gpm | `_gpm` | `volume_flow_rate` |
| Memory | bytes | `_b` | `data_size` |

Firmware publishes no volume. Gallon totals (`water`, `total_increasing`) are HA's
(FR-FL6, FR-HA5).

### 1.4 QoS, retain and cadence

| Kind | QoS | Retained | Cadence |
|---|---|---|---|
| `status` | 1 | yes | On connect (`online`) and as LWT (`offline`) |
| Discovery | 1 | yes | On connect and on HA birth |
| `state/health` | 1 | yes | On change and every 60 s |
| Other `state/*` | 0 | no | On change and every 60 s, except `state/pressure` (FR-P8) |
| `event/*` | 1 | no | When the event happens |
| `cmd/*` (inbound) | 1 | per command | — |

- **HA birth.** Firmware subscribes to `homeassistant/status`. When it reads `online`, it
  republishes Discovery and every `state/*` topic within 5 s. That replaces retaining the
  state topics after an HA restart.
- **"On change"** means any field other than `ts` and `uptime_s` changed, subject to the
  deadbands listed per topic. Publishing is throttled to at most 2 messages per second per
  topic, and a newer value replaces one still waiting.
- **The network never blocks `logic`** (§7.2). A publish that can't go out is dropped,
  but the event behind it is in the flash event ring, and `event/outage` (§3.11) summarizes
  those on reconnect (FR-A2).

### 1.5 Client and broker access

- **Client library:** `bertmelis/espMqttClient@1.7.3`, pinned. It publishes at QoS 1 and
  sizes its buffers per message, so §1.2's limits need no build flag. Run its loop from
  `comms`, not its own FreeRTOS task, so `logic` never waits on it (§7.2).
- **Broker:** the Mosquitto add-on on HA (`mc-home-assistant`), port 1883, plain TCP on the
  LAN. No TLS: the broker and the controller share a trusted LAN, and TLS would cost about
  40 KB of heap and certificate handling on the device.
- **Credentials:** AquaLink connects as its own broker user, `aqualink_mqtt_user`, never as
  HA's user or a shared one. The user name and password live in NVS and are set from the panel or
  IF-02's local access path, never over MQTT. `state/config` never shows them.
- **Client ID** is `device_id`. The session is clean: firmware resubscribes on every
  connect, and the retained `cmd/away` and `homeassistant/status` arrive again.
- **HA's MQTT options:** turn on **Birth message retain** and **Will message retain**, both off by default (Settings,
  Devices & services, MQTT, Configure). Without them `away.ha_online` is `null` after every reconnect, and the
  controller stays at `home` until HA restarts (§4.3). On since 2026-12-25. `mc-home-assistant` doesn't record the setting.
- **ACL** on the broker. Unlisted topics are denied:

  | User | Read | Write |
  |---|---|---|
  | `aqualink_mqtt_user` | `aqualink/<device_id>/cmd/#`, `homeassistant/status`, `droplet-<id>/#` | `aqualink/<device_id>/#` except `cmd/#`, `homeassistant/device/<device_id>/config`, `homeassistant/device/<device_id>/+/config` |
  | `homeassistant`, `addons` (HA and its apps) | `#` | `#` |

  The Droplet's prefix is set from the service console: `droplet prefix <prefix> confirm`, in use within 2 s. A new
  prefix needs its own read line in the ACL first.

  With this ACL, a compromised or misbehaving AquaLink can't publish a command, and no
  client other than HA and its apps can command AquaLink. HA's users keep `readwrite #`
  because the Mosquitto app requires it. The ACL lives in `mc-home-assistant`
  (`share/mosquitto/`), deployed to the app's `/share/mosquitto/` folder (HA-01). The other
  users on the broker keep their current access, plus a deny on `aqualink/#`.

---

## 2. Topic summary

| Topic | Dir | Retained | Phase | Content |
|---|---|---|---|---|
| `status` | pub, LWT | yes | 1A | `online` / `offline` |
| `state/uv` | pub | no | 1A | §3.2 |
| `state/valve` | pub | no | 1A | §3.3 |
| `state/health` | pub | yes | 1A | §3.1: roll-up, alerts, home/away, device |
| `state/pump` | pub | no | **1A partial**, 2 | §3.4: `running` from DI 4 in 1A |
| `state/pressure` | pub | no | 1B | §3.5 |
| `state/power` | pub | no | 2 | §3.6 |
| `state/temperature` | pub | no | 2 | §3.6a |
| `state/anomaly` | pub | no | 1B partial, 2 | §3.7 |
| `state/config` | pub | no | 1B | §3.8: current runtime configuration |
| `state/spare` | pub | no | 1A | §3.12: spare relays K2–K4 and inputs DI 6–8 (FW-26) |
| `state/system` | pub | no | 1A | §3.13: water-system state, panel lock, interlock test (FW-27, FW-30) |
| `event/command` | pub | no | 1A | §3.9: result of every inbound command |
| `event/outage` | pub | no | 1A | §3.11: FR-A2 summary after each reconnect |
| `diag/raw` | pub | no | 1B | §3.10: FR-DX2, only while enabled |
| `cmd/system` | sub | no | 1A | §4.2b: water system on or off (FW-27) |
| `cmd/setting` | sub | no | 1A | §4.6a: one operating setting (FW-27) |
| `cmd/uv` | sub | no | 1A | §4.1 |
| `cmd/valve` | sub | no | 1A | §4.2 |
| `cmd/relay2`, `cmd/relay3`, `cmd/relay4` | sub | no | 1A | §4.2a: spare relays (FW-26) |
| `cmd/away` | sub | **yes** | 1A | §4.3 |
| `cmd/service` | sub | no | **1A partial**, 2 | §4.4 |
| `cmd/hydrant` | sub | no | 2 | §4.5 |
| `cmd/config` | sub | no | 1B | §4.6 |
| `homeassistant/device/<device_id>/<group>/config` | pub | yes | 1A | §6.1: HA device Discovery, one message per group |
| `homeassistant/device/<device_id>/config` | pub | yes | 1A | §6.1a: only the marker that moves entities off this topic |
| `homeassistant/status` | sub (external) | — | 1A | HA birth and will |
| `droplet-49B0/state`, `droplet-49B0/health` | sub (external) | — | 2 | FR-FL1. The prefix is a console setting (§1.5) |

**Against IF-01's list.** IF-01 named `status`, `state/uv`, `state/valve`, `state/health`,
`cmd/uv`, `cmd/valve` and `cmd/away` for Phase 1A. This contract adds three to 1A:

- `state/pump`, `running` only: Phase 1A reports pump on/off from DI 4 (§12, FW-06, HA-01).
- `cmd/service`, `ack`, `ack_info_alerts` and `lamp_replaced` only: FR-D7 needs a remote
  ack for informational alerts, and lamp hours (FR-UV5) start counting in 1A.
- `event/command`: FR-A5 rejections are otherwise visible only on the serial log.

---

## 3. Published topics

### 3.1 `state/health` — 1A, retained

The roll-up HA notifies from (FR-D6), the active alert list (FR-D7), home/away as firmware
sees it, and device facts.

```json
{
  "ts": "2026-12-06T14:03:12Z",
  "uptime_s": 86412,
  "rollup": "fault",
  "reason": "UV fault latched: not ready 300 s after warm-up. Clear at the panel",
  "alerts": [
    {
      "id": "uv_fault",
      "class": "safety",
      "severity": "alarm",
      "active": true,
      "acked": false,
      "log_only": false,
      "raised_ts": "2026-12-06T02:11:40Z",
      "raised_uptime_s": 43520,
      "last_ts": "2026-12-06T02:11:40Z",
      "count": 1,
      "reason": "Not ready 300 s after warm-up"
    }
  ],
  "alert_count": 1,
  "control_mode": "manual",
  "reset": {"uv_reset": "hold", "valve_reset": "reopen", "uv": "held", "valve": "reopened", "reason": null},
  "features": {"pressure": "observe", "pump": "off", "mains": "off", "droplet": "off", "temperature": "off"},
  "memory": {"free_b": 141320, "min_free_b": 118204, "largest_block_b": 90100},
  "away": {"reported": "away", "effective": "home", "age_s": 2140, "ha_online": true},
  "device": {
    "fw": "0.1.0+g1a2b3c4",
    "config_schema": 1,
    "boot_reason": "watchdog",
    "wifi_rssi": -61,
    "ip": "192.0.2.80"
  }
}
```

| Field | Type | Phase | Meaning |
|---|---|---|---|
| `rollup` | `ok` \| `attention` \| `fault` | 1A | §5.3 |
| `reason` | string | 1A | One line for a notification: the reason of the alert that sets the roll-up, plus the action when there is one. `"OK"` when `rollup` is `ok` |
| `alerts` | array of alert records | 1A | Every record still listed (§5.2), most severe first, then newest first. As many as fit §1.2, at most 16; `alert_count` is the true count |
| `alert_count` | integer | 1A | Listed records, including any beyond 16 |
| `control_mode` | `manual` \| `auto` | 1A | §4.0. Read-only over MQTT |
| `reset.uv_reset` | `off` \| `hold` | 1A | FR-A8 setting. Read-only over MQTT |
| `reset.valve_reset` | `close` \| `reopen` \| `hold` | 1A | FR-A8 setting. Read-only over MQTT |
| `reset.uv` | `off` \| `held` | 1A | What the last boot did with UV. `off` also if it was already off |
| `reset.valve` | `closed` \| `reopening` \| `reopened` \| `held` | 1A | What the last boot did with the valve. `reopening` until the resumed request opens it; `closed` if that's cancelled |
| `reset.reason` | `cold_boot` \| `no_record` \| `mismatch` \| `latched` \| `not_validated` \| `crash_loop` \| `null` | 1A | Why a relay that its setting would have kept was turned off. `null` if none was |
| `features.<name>` | `off` \| `observe` \| `on` | 1A | §4.0a setting, one field per feature. Read-only over MQTT |
| `memory.free_b` | integer | 1A | Free heap in internal RAM now (FR-DX7) |
| `memory.min_free_b` | integer | 1A | Its lowest value since boot |
| `memory.largest_block_b` | integer | 1A | The largest block that can be allocated. It falling while `free_b` holds means fragmentation |
| `away.reported` | `home` \| `away` \| `null` | 1A | Last `cmd/away` value received, `null` if none since boot |
| `away.effective` | `home` \| `away` | 1A | What firmware acts on after the staleness rule (§4.3) |
| `away.age_s` | integer or `null` | 1A | Seconds since the last `cmd/away` message |
| `away.ha_online` | boolean or `null` | 1A | Last `homeassistant/status`, `null` if none since connect |
| `device.fw` | string | 1A | Firmware version and git hash |
| `device.config_schema` | integer | 1A | FR-C2 schema version |
| `device.boot_reason` | `power_on` \| `watchdog` \| `panic` \| `brownout` \| `software` \| `other` | 1A | ESP reset reason, simplified |
| `device.wifi_rssi` | integer dBm | 1A | |
| `device.ip` | string | 1A | |

`memory`, `away.age_s` and `device.wifi_rssi` change all the time, so a change in them alone
doesn't publish; the 60 s heartbeat carries them.

### 3.2 `state/uv` — 1A

**What the Viqua D4+ reports.** One dry contact: energized when ready, unenergized when
unpowered, warming up or in any fault. Nothing else leaves the unit; lamp life, UV
intensity and error codes are on its LCD only. So firmware can't tell warm-up from a lamp
failure except by time (FR-UV3), and every lamp figure below is AquaLink's own count of
time with the AC relay on, not the Viqua's counter. The two drift apart if the Viqua is
ever powered outside AquaLink's relay.

| Field | Type | Phase | Meaning |
|---|---|---|---|
| `mode` | `auto` \| `on` \| `off` | 1A | Commanded mode, persisted (§4.1). `auto` only in `auto` control mode, `on` only in `manual` |
| `state` | `off` \| `warming` \| `ready` \| `fault` | 1A | Interlock UV state. `fault` while either UV latch is set |
| `power` | boolean | 1A | AC module relay energized |
| `ready` | boolean or `null` | 1A | Debounced DI 2, inverted: `true` = Viqua reports ready. `null` while the valve branch is lost (FR-V8), when DI 2 means nothing |
| `warmup_remaining_s` | integer or `null` | 1A | Seconds left of the FR-UV3 timeout while `warming`, else `null` |
| `pending` | `on` \| `off` \| `null` | 1A | A change held by FR-UV4 minimum on- or off-time, or an `off` held by FR-V10 |
| `pending_s` | integer or `null` | 1A | Seconds until `pending` takes effect |
| `off_reason` | `boot` \| `command` \| `mains_loss` \| `panel_shutdown` \| `null` | 1A | Why power is off. `null` while on. `panel_shutdown`: turned off at the panel. HA's away sequence shows as `command` |
| `fault_latched` | boolean | 1A | FR-UV6 latch, including the FR-UV3 timeout |
| `sense_fault_latched` | boolean | 1A | FR-UV8 latch |
| `lamp_h` | number, 0.1 h | 1A | Lamp hours since the last `lamp_replaced` (FR-UV5) |
| `lamp_d` | integer | 1A | Days since the last `lamp_replaced`, or since first boot if never. On the wall clock while it's known, else on monotonic time |
| `lamp_replaced_ts` | string or `null` | 1A | When `lamp_replaced` was last received, persisted. `null` if never. If the wall clock was unknown then, `null` until it's known, then back-dated by monotonic time |
| `lamp_starts` | integer | 1A | Lamp power-ons (AC relay off to on) since the last `lamp_replaced` |
| `lamp_status` | `ok` \| `warning` \| `alarm` | 1A | Against the 11- and 12-month limits |

Deadband: `lamp_h` changes alone don't trigger a publish (a `lamp_starts` change comes with a `power` change); the heartbeat carries them.

### 3.3 `state/valve` — 1A

| Field | Type | Phase | Meaning |
|---|---|---|---|
| `mode` | `auto` \| `open_request` \| `closed` | 1A | Commanded mode (§4.2). `auto` and `closed` persist; `open_request` doesn't (§4.0) |
| `state` | `open` \| `closed` \| `fault` | 1A | FR-V3. `open` while Relay 1 is energized and DI 1 shows 12 V; `fault` while a valve latch is set; else `closed`. The valve has no position feedback, so `open` means "powered open", and travel isn't modeled |
| `relay` | boolean | 1A | Relay 1 energized |
| `v12` | boolean or `null` | 1A | Debounced DI 1: 12 V at the valve |
| `branch` | boolean | 1A | Debounced DI 5: valve branch live after the fuse |
| `closed_reason` | `boot` \| `command` \| `no_request` \| `uv_not_ready` \| `uv_fault` \| `valve_fault` \| `interlock_fault` \| `branch_lost` \| `mains_loss` \| `null` | 1A | Why firmware holds the valve closed. `null` while open. With several, the first in this list order. `no_request`: `manual` control mode, and no open request is in force since the last close |
| `dwell_s` | integer or `null` | 1A | Seconds until FR-V6's minimum closed time allows the next open |
| `pending` | `closed` \| `null` | 1A | A planned close held by FR-V10's minimum open time, or by the interlock test |
| `pending_s` | integer or `null` | 1A | Seconds until `pending` takes effect |
| `circuit_fault_latched` | boolean | 1A | FR-V7 latch |
| `branch_fault_latched` | boolean | 1A | FR-V8 latch |

### 3.4 `state/pump` — 1A partial, 2

| Field | Type | Phase | Meaning |
|---|---|---|---|
| `running` | boolean or `null` | 1A | Pump on. From DI 4 in 1A; from AI4 once `source` is `ct` |
| `source` | `di4` \| `ct` | 1A | What `running` comes from |
| `legacy_switch` | boolean or `null` | 1A | Debounced DI 4, kept through commissioning for cross-checks (FR-WP2) |
| `current_a` | number, 0.01 A, or `null` | 2 | AI4. `null` while `ct_valid` is false |
| `ct_valid` | boolean or `null` | 2 | FR-WP11. `null` until it's known |
| `cycles_today` | integer or `null` | 2 | FR-WP6, from midnight US Eastern, fixed in firmware. `null` while the wall clock is unknown. A clock set back over midnight doesn't clear it again |
| `cycles_per_h` | number or `null` | 2 | Rolling hour. `null` until 50 minutes of it have been seen |
| `run_h_total` | number, 0.01 h, or `null` | 2 | Monotonic total |
| `starts_total` | integer or `null` | 2 | Monotonic total |
| `mean_cycle_s` | integer or `null` | 2 | Complete cycles in the last 24 h. `null` without one |
| `duty_pct` | number or `null` | 2 | Rolling 24 h, as a share of the time seen. `null` for the first hour |
| `last_start` | object or `null` | 2 | FR-WP3, the start surge: `surge_peak_a`, `surge_peak_clipped` (boolean), `surge_ms` (start until current falls below `surge_end_ratio` × steady current), `surges` (integer) |
| `last_cycle` | object or `null` | 2 | FR-WP5, published when the pump stops: `start_ts`, `run_s`, `steady_a`, `steady_dev_a`, `steady_max_a`, `p1_start_psi`, `p1_end_psi`, `rise_psi_s` |
| `baseline` | object or `null` | 2 | FR-WP3, FR-WP4, learned over the first healthy cycles: `surge_peak_a`, `surge_ms`, `steady_a`, `steady_dev_a` (each `null` while learning), `cycles_learned` (integer) |
| `ext` | object | 3 | Reserved for extended metrics, such as Phase 3 fast-path surge shape (§6.4). `{}` until then; readers ignore what they don't know |

**Pump health metrics.** These four, per start or cycle, are what gauge the pump and its
control box:

| Metric | Field | Window | Points at |
|---|---|---|---|
| Surge peak | `last_start.surge_peak_a` | Start window (`pump_start_window_s`) | Locked-rotor current. Clipped at 20 A in Phase 2, so relative only |
| Surge duration | `last_start.surge_ms` | Start window | Start capacitor and start relay: a slow or repeated surge |
| Steady current | `last_cycle.steady_a` | After the start window until stop | Load: a rise means a dragging motor or high head; a fall means dry running or a broken shaft |
| Steady deviation | `last_cycle.steady_dev_a` | Same | Standard deviation of the steady samples: an unsteady load, such as air, cavitation or a failing bearing |

Each compares against `baseline`. On the Phase 2 path, a sample every 40 ms behind the
transducer's lag sets the floor on `surge_ms`; FR-WP3 says what that resolves.

**Until `pump_on_a` and `pump_off_a` are set,** `current_a` and `ct_valid` read, and every count, total and baseline is
`null`. So is `running` once `pump` is `on`. The rolling figures start again at a boot.

Deadband for `current_a`: 0.2 A.

### 3.5 `state/pressure` — 1B

Published per FR-P8: 1 Hz while a draw is in progress, otherwise on change with a 0.5 psi
deadband and the 60 s heartbeat. Not published while the `pressure` feature is `off` (§4.0a).
Pressures are in steps of 0.01 psi, the slope 0.001 psi/s. The deadband is `p_deadband_psi`. A change
of validity, fault, calibration, `stable` or offset publishes at once, within §1.4's limit.

| Field | Type | Meaning |
|---|---|---|
| `p1`, `p2` | object | One per channel: `psi` (instantaneous), `mean_psi`, `min_psi`, `max_psi`, `slope_psi_s` (FR-P5 window), `valid` (boolean, FR-P4), `fault` (`open_or_short_low` \| `short_high` \| `rail` \| `modbus` \| `null`), `calibrated` (boolean). Numbers are `null` while `valid` is false. `slope_psi_s` is also `null` until half the window has been seen. `valid` false with `fault` `null` means no reading yet |
| `dp_psi` | number or `null` | ΔP = P1 − P2, offset applied (FR-P6, FR-P7) |
| `dp_mean_psi` | number or `null` | Rolling mean of `dp_psi` |
| `dp_offset_psi` | number or `null` | Current auto-zero offset (FR-P7). `null` until there's one; `dp_psi` is uncorrected until then |
| `rail_v` | number, 0.001 V, or `null` | AI3 |
| `stable` | boolean | Pressures stable per FR-P7 |
| `interval` | object or `null` | FR-FC1 and FR-FC2, for the last completed Droplet interval: `seq` (integer, increments per Droplet `state` message), `end_ts`, `dur_s`, `flow_gpm` (derived, FR-FL3, without the deadband, so idle noise can make it negative), `dp_mean_psi`, `qualifying` (boolean). HA deduplicates on `seq`, which can skip |

Phase 2 fills `interval`. In 1B it's `null`.

### 3.6 `state/power` — 2

| Field | Type | Meaning |
|---|---|---|
| `mains` | boolean or `null` | Debounced DI 3 |
| `mains_absent_s` | integer or `null` | Seconds absent in this outage, `null` while present or unknown. A return shorter than 10 s pauses it, and a reset starts it again (FR-PW1) |
| `mains_loss_shutdown` | boolean or `null` | FR-PW4 mains-loss shutdown in force. Always `false` at `observe` |
| `last_ride_through_s` | integer or `null` | FR-PW6: duration of the last ride-through |
| `last_ride_through_end` | `restored` \| `shutdown` \| `null` | How it ended |
| `ride_throughs` | integer or `null` | Count since commissioning. HA keeps the trend. `null` while flash can't be read |
| `enclosure_f` | number, 0.1 °F, or `null` | LM75 |
| `vin_v` | number, 0.01 V, or `null` | INA226 bus voltage (FR-PW7). `null` at 0 V: the board can't report a failed read |

### 3.6a `state/temperature` — 2

| Field | Type | Meaning |
|---|---|---|
| `tank_f` | number, 0.1 °F, or `null` | Pressure tank shell, AI6 |
| `uv_chamber_f` | number, 0.1 °F, or `null` | Viqua chamber body, AI7 |
| `pipe_air_f` | number, 0.1 °F, or `null` | Air beside the most exposed pipe, AI8 |
| `faults` | object | `tank`, `uv_chamber`, `pipe_air`: each `open` \| `short` \| `rail` \| `modbus` \| `null`. The temperature is `null` while its fault is set, and with `fault` `null` too before the first reading |

Deadband: 0.5 °F.

### 3.7 `state/anomaly` — 1B partial, 2

Published while `pressure` or `droplet` isn't `off`.

| Field | Type | Phase | Meaning |
|---|---|---|---|
| `low_pressure` | `ok` \| `warning` \| `alarm` \| `tripped` \| `null` | 1B | FR-P9. `null` while P1 is invalid |
| `unmetered_draw` | boolean or `null` | 2 | FR-D1. `null` while Droplet is stale |
| `unmetered_draw_s` | integer or `null` | 2 | How long it's been true |
| `hydrant` | boolean or `null` | 2 | FR-D2 toggle in force. `null` while `droplet` is `off` |
| `hydrant_expires_s` | integer or `null` | 2 | Seconds until it auto-expires |
| `decay_psi_min` | number or `null` | 2 | FR-D4 passive decay rate while its conditions hold |
| `away_decay` | object or `null` | 2 | FR-D5, last away test: `start_ts`, `dur_s`, `drop_psi`, `rate_psi_min`, `baseline_psi_min`, `exceeded` (boolean, `null` without a baseline). It can be from before a restart |
| `droplet` | object | 2 | FR-FL5: `fresh` (boolean or `null`), `state_age_s`, `health_age_s` (integers or `null`), `flow_gpm` (derived, deadband applied, or `null`) |

### 3.8 `state/config` — 1B

The runtime configuration (FR-C1): `{"ts", "uptime_s", "schema": 1, "values": {<key>: <value>, ...}}`
with every key from §4.6 that the firmware has, whatever the feature settings. A key not yet set
is `null`. Published on connect, on HA birth, after every accepted `cmd/config`, and every 60 s,
so an entity that Discovery has just added gets its value. A Jinja template must read it as
`value_json['values']['<key>']`: `value_json.values` is the dict's own method. HA number entities read their state from it. It never holds a local setting, a
calibration constant or a credential.

### 3.9 `event/command` — 1A

One message per inbound command on any `cmd/*` topic, after it's validated.

| Field | Type | Meaning |
|---|---|---|
| `topic` | string | Relative topic, such as `cmd/valve` |
| `payload` | string | The payload as received, cut to 64 bytes |
| `result` | `accepted` \| `deferred` \| `rejected` \| `ignored` | `deferred`: valid and stored, but a timer or interlock holds the effect. `ignored`: valid and already in force |
| `reason` | string or `null` | One of the codes in §4.7, then free text |

`cmd/away` heartbeats that don't change the value are `ignored` and **not** published, so
this topic carries no 10-minute noise.

### 3.10 `diag/raw` — 1B

FR-DX2. Published at 1 Hz only while the `diag_raw` config key is true; it reverts to false
at reboot. Fields: `ts` and `uptime_s` (§1.2), `regs` (array of 8 raw register values),
`volts` (8 numbers, from mV), `ratio_p1` and `ratio_p2` (AI1/AI3 and AI2/AI3, FR-P2),
`sample_age_ms` (the age of the stalest new sample on AI1–AI3, FR-P1), `modbus_errors`
(failed reads since boot). Numbers are `null` before the first good read. Not part of
Discovery.

### 3.11 `event/outage` — 1A

FR-A2. One message after each broker connection, covering the time since the broker last
acknowledged one. A summary, not a replay: the events themselves stay on the device and are
read with the console's `events show`. A reboot counts as an outage, so one follows every
boot. Besides `ts` and `uptime_s`:

| Field | Type | Meaning |
|---|---|---|
| `start_ts` | string or `null` | When the link was lost. After a power loss or crash while connected, the boot that followed it |
| `duration_s` | integer or `null` | From then to now. `null` if a reboot fell in between and the wall clock wasn't known on both sides |
| `boots` | integer | Boots in the outage |
| `events` | integer | Events recorded in it, not counting the link's own |
| `first_seq`, `last_seq` | integer | Their range in the event ring |
| `truncated` | boolean | The ring has overwritten the start, so the counts are low |
| `alerts` | array | `{"id", "raises"}` for each alert raised in it, as many as fit §1.2. `state/health` has the current list |

A message the broker doesn't acknowledge isn't lost: the next summary covers that outage too.

### 3.12 `state/spare` — 1A (FW-26)

The spare relays and inputs (FR-A9, FR-DI4). Each has an enable setting, default off, set
with `cmd/setting` (§4.6a) or the service console.

| Field | Type | Meaning |
|---|---|---|
| `relay2`, `relay3`, `relay4` | boolean or `null` | The relay is energized. `null` while it's disabled, when it's always off |
| `input6`, `input7`, `input8` | boolean or `null` | Debounced DI 6–8, energized = `true`. `null` while it's disabled or the input is invalid |
| `enabled` | array of strings | Which of the six are enabled, by field name, such as `["relay4", "input6"]` |

Information only: nothing in the interlock or the features reads any of it. Relay 1 and the AC
relay aren't here; they're in `state/valve` and `state/uv`.

### 3.13 `state/system` — 1A (FW-27)

UV and the valve seen as one water system (FR-A10). Published on every change, and with the other
`state/*` topics.

| Field | Type | Meaning |
|---|---|---|
| `on` | boolean | The system is turned on: the UV mode isn't `off`. It doesn't mean water is flowing |
| `phase` | see below | What it's doing now |
| `phase_s` | integer or `null` | Seconds left, for a phase with a timer |
| `locked` | boolean | The panel is locked: HA and the console can't turn anything on (§4.2b). Persisted |
| `planned` | boolean | The latest UV or valve change was commanded. `false` when firmware made it by itself, such as a latch, a mains loss or recovery after a power cut |
| `interlock_test` | object or `null` | The latest FR-UV9 test, persisted: `result` (`passed` \| `failed` \| `inconclusive`), `ts`, and `drop_s` (number, 0.1 s, UV off to 12 V gone; `null` unless `passed`). Seen by a 0.5 s tick after a 0.2 s debounce, so it reads up to about 0.7 s long. `null` if never run |

| `phase` | Meaning | `phase_s` counts to |
|---|---|---|
| `fault` | A safety latch is set. Comes before every other phase | — |
| `mains_loss` | A mains-loss shutdown holds it off | — |
| `off` | UV off by command | — |
| `off_wait` | A planned off is waiting out FR-UV4 or FR-V10 | UV off |
| `testing` | FR-UV9's test is running | Its limit |
| `uv_wait` | UV is waiting out its minimum off-time | UV on |
| `uv_warming` | UV on, Viqua not ready yet | The warm-up timeout |
| `valve_wait` | UV ready, valve waiting out its dwell | Valve open |
| `valve_closed` | UV ready, and nothing asks the valve to open | — |
| `on` | Valve powered open | — |

---

## 4. Commands

### 4.0 Control mode — 1A

`control_mode` decides whether firmware may turn UV on or open the valve by itself. It
mirrors how the system runs today: Indigo switches the valve circuit on and off by hand
through the Zen17, and the Viqua contact keeps it safe.

| | `manual` (default) | `auto` |
|---|---|---|
| UV on | Only on a `cmd/uv on` or a panel enable | Whenever it isn't commanded off (`off` from anywhere, or a panel shutdown) and no mains-loss shutdown holds it off |
| Valve open | Only on a `cmd/valve open_request` or a panel enable, and only through the interlock | Whenever the interlock allows |
| After a warm reset (FR-A8) | Per `uv_reset` and `valve_reset`. By default UV stays on, and an open request in force resumes after validation | UV the same. The valve opens when the interlock allows, whatever `valve_reset` says |
| After a power loss or a mains-loss shutdown | UV off and valve closed until commanded | UV back on; valve opens when UV is ready |
| After firmware closes the valve or turns UV off | Stays that way until the next command | Reopens or repowers when the cause clears |

- **`auto` is kept and fully built**, including UV restore after a reboot or mains-loss shutdown. It's off
  while the mode is `manual`, and that's the default.
- **Protective actions run the same in both modes.** The interlock, the latches, the mains-loss shutdown and
  panel shutdown close the valve and turn UV off whatever the mode. Only the step back on is
  different.
- **In `manual`, an open request is one-shot.** It's `deferred` while only UV warm-up or
  the dwell holds it, and the valve opens when they clear. That matches today, where the
  Zen17 powers the circuit and the valve opens when the Viqua contact closes. Any close
  cancels the request: a command, a latch, a mains-loss or panel shutdown, a power loss. The valve
  then stays closed until a new request. The close that FR-A8 makes during a warm reset with
  `valve_reset` at `reopen` is the exception: the request survives it.
- **Boot and mains-loss recovery in `manual`** (decided 2026-12-06, revised 2026-12-19). After a
  boot that doesn't hold UV (a power loss, or FR-A8 turning it off), and when a mains-loss
  shutdown ends, UV stays off and the valve stays closed until each gets a new command.
  Whenever firmware turns UV off in `manual`, its mode becomes `off`, so `state/uv` and
  HA's switch show what will happen. The accepted cost: after such a boot the house has no
  water until someone turns UV on and requests the valve, then waits out the warm-up.
- **The mode is changed with `cmd/setting` (§4.6a) or the service console** (TCP on the LAN, or USB
  serial, D35), and persisted. HA asks for confirmation first. It's reported in
  `state/health.control_mode`. The installed system runs in `auto` (D39).
- **`uv_reset` and `valve_reset` (FR-A8)** follow the same rule, reported in `state/health.reset`.
- **The panel lock applies in both modes** (§4.2b).
- **A change of mode changes nothing physical.** Going to `manual`, a UV mode of `auto`
  becomes `on`. While a mains-loss shutdown holds UV off, any UV mode becomes `off` instead. A valve mode of `auto` becomes `open_request` if the valve is open, else
  `closed`. Going to `auto`, the modes stay until HA sends `auto`.

### 4.0a Feature settings — 1A

FR-C8. Five features, each `off`, `observe` or `on`: `pressure`, `pump` (the CT), `mains`,
`droplet` and `temperature`. Valve, UV and pump on/off from DI 4 are always active.

| Setting | Topics and entities | Alerts (§5.4) | Acts |
|---|---|---|---|
| `off` (default) | Not published, not in Discovery | Not raised. One already listed is withdrawn | No |
| `observe` | Yes | Raised as `log_only`, whatever the alert's own setting | No |
| `on` | Yes | Raised, `log_only` per the alert's own setting | `mains` only: the mains-loss shutdown (FR-PW4) |

- **Set with `cmd/setting` (§4.6a) or the service console,** and persisted. `cmd/config` has no key for
  one. They're reported in `state/health.features`.
- **A missing or unreadable setting is `off`.** The unreadable one also raises `config_reset`.
- **A topic shared with something always active** keeps publishing with a feature `off`:
  `state/pump` carries DI 4's fields. The feature's own fields are left out while it's `off`, and it has no
  entities then to read them.
- **`cmd/config` still accepts a feature's keys while it's `off`**, so it can be set up first.

### 4.1 `cmd/uv` — 1A

| Payload | Control mode | Effect |
|---|---|---|
| `on` | `manual` | Power UV on. Persisted |
| `auto` | `auto` | UV is under firmware control: on, except while a mains-loss shutdown holds it off, and back on after a reboot or when that ends. Persisted |
| `on` | `auto` | Same as `auto` |
| `auto` | `manual` | `rejected`, `control_mode` |
| `off` | either | Hold UV off until the next `on`/`auto`, from anywhere. Persisted |

- **`off` runs the interlock test** (FR-UV9) if the valve is powered open. It isn't a separate command.
- `on`/`auto` while the panel is locked is `rejected` with `panel_locked` (§4.2b).
- A change inside the FR-UV4 minimum on- or off-time is `deferred` and applied when the
  timer expires. A later command replaces a deferred one.
- `off` while the valve is inside its FR-V10 minimum open time is `deferred` with
  `valve_min_open`, because turning UV off cuts the valve's 12 V.
- `on`/`auto` while a UV latch is set is accepted. UV may run; the valve stays closed until
  the panel clears the latch.
- **Why `on` equals `auto` in `auto` mode.** The PRD defines no case where firmware turns
  UV off that a manual "on" should override, and a manual "on" must not override the mains-loss shutdown.

### 4.2 `cmd/valve` — 1A

| Payload | Control mode | Mode set | Effect |
|---|---|---|---|
| `open_request` | `manual` | `open_request` | Open once through the interlock (§4.0). `accepted` if it opens now; `deferred` if only UV warm-up or the dwell holds it; else `rejected` with the blocking reason (`interlock: uv_not_ready`, `interlock: uv_fault`, ...). Not persisted |
| `open_request` | `auto` | `auto` | As `auto`, but answer now: `accepted` if the valve can open within its dwell, else `rejected` with the blocking reason. A rejected request leaves the mode unchanged |
| `auto` | `auto` | `auto` | Open whenever the interlock allows: UV ready, no latch, no mains-loss shutdown, dwell elapsed. Persisted |
| `auto` | `manual` | — | `rejected`, `control_mode` |
| `closed` | either | `closed` | Close and stay closed (FR-V5 `force_closed`). Persisted |

- `closed` inside the FR-V10 minimum open time is `deferred` with `valve_min_open`, and the valve
  closes when it ends. An `open_request` or `auto` before then replaces it. Protective closes
  never wait.
- `closed` during the interlock test is `deferred` with `interlock_test`: the valve closes when it ends.
- `open_request`/`auto` while the panel is locked is `rejected` with `panel_locked` (§4.2b).
- There's no `open` or force-open payload (FR-V5). The valve opens only through the
  interlock, and the hardware series contact still governs (R-LEGACY-1).
- After boot the valve is closed until validation, whatever the persisted mode (FR-V4), except
  after a warm reset with `valve_reset` at `hold` (FR-A8).

### 4.2a `cmd/relay2`, `cmd/relay3`, `cmd/relay4` — 1A (FW-26)

Bare strings `on` and `off`, for the spare relays K2–K4 (FR-A9).

- The relay is named by the topic, and these three are the only ones. `cmd/relay1` and any other
  name are `rejected` with `unknown_value`, so no payload can reach Relay 1 or the AC relay.
- A relay whose enable setting is off refuses both with `rejected`, `disabled`. Disabling a relay
  that's on turns it off.
- `on` and `off` are `accepted`, or `ignored` if already in force. There's no timer and no
  interlock, and the control mode doesn't matter.
- The state holds while MQTT or Wi-Fi is down. A warm reset with a valid record keeps it, whatever
  `uv_reset` and `valve_reset` say; anything that makes FR-A8 turn every relay off, and a power
  loss, leaves every spare off until commanded.

### 4.2b `cmd/system` — 1A (FW-27)

Bare strings `on` and `off` (FR-A10). The same in both control modes.

| Payload | Effect |
|---|---|
| `on` | As `cmd/uv on`, plus an open request (`manual`) or valve mode `auto` (`auto`). `deferred` while a timer or warm-up holds it, with §4.1's and §4.2's codes. `rejected` with `panel_locked`, or with `interlock: <reason>` while a safety latch is set |
| `off` | As `cmd/uv off`: waits out the minimum times, runs the interlock test, and closes the valve. Persisted |

- **An `off` cancels an open request,** and an `on` during `off_wait` cancels the `off`. Once `testing` has
  started, `on` is `deferred` with `uv_min_off_time`.
- **Panel lock.** Set and removed only at the panel, and kept through a power loss. No command here changes it. While
  it's on, every `on`, `auto` and `open_request` on `cmd/system`, `cmd/uv` and `cmd/valve` is `rejected` with
  `panel_locked`, even one already in force. `off` and `closed` work as always, and so do every other command and
  setting. It doesn't stop what firmware does by itself: in `auto` a system that was on still returns after a
  power cut. One that was off stays off.
- **The panel's "Off now, no test"** (FR-UI4) has no command here.

### 4.3 `cmd/away` — 1A, retained

Published by HA (FR-HA1, HA-01).

```json
{"state": "away"}
```

- `state` is `home` or `away`. Anything else is `rejected`.
- **HA publishes it retained, on every change and every 10 minutes**, and on HA start.
- **Staleness (FR-HA2).** Firmware treats the state as `home` unless all of these hold:
  a `cmd/away` message has arrived since boot, the last one arrived within the
  `away_stale_s` limit (default 1800 s), and the last `homeassistant/status` was `online`.
  The age is measured from receipt on the monotonic clock, not from any payload time.
- `away` enables only passive behavior (FR-HA2). Firmware never starts a shutdown from it; HA's guided sequence (FR-HA3) sends `cmd/system`.
- **What it changes:** while `away`, any unmetered draw alerts (FR-D3), the passive decay check stops (FR-D4), and an
  away test can start with the system off (FR-D5).

### 4.4 `cmd/service` — 1A partial, 2

```json
{"action": "ack", "id": "lamp_age"}
```

| `action` | Other fields | Phase | Effect |
|---|---|---|---|
| `ack` | `id`: alert ID | 1A | Acknowledge one informational alert. `rejected` with `requires_panel` for a safety alert (FR-A6), `rejected` with `unknown_value` for an ID not listed |
| `ack_info_alerts` | — | 1A | Acknowledge every listed informational alert. Safety alerts are untouched |
| `lamp_replaced` | — | 1A | Reset lamp hours and days and set `lamp_replaced_ts` (FR-UV5). HA resets gallons since lamp change from the `event/command` it produces (FR-HA5) |
| `filter_replaced` | — | 2 | Clear the ΔP offset's history, so the next auto-zero starts it afresh (FR-P7). `accepted` even if the flash write fails, as for `reset_baseline`. Filter dates and gallons are HA's (FR-HA5, FR-HA8): HA's button records the date in its own helper and sends this action. Firmware keeps no filter date |
| `reset_baseline` | `target`: `pump_start` \| `pump_current` \| `away_decay` \| `dp_offset` | 2 | Restart learning for that baseline. `accepted` even if the flash write fails: that's logged and tried again. |

**No action clears a safety latch, and none ever will.** That includes any future action.
The only clear is the panel (FR-UV6, FR-UI3).

### 4.5 `cmd/hydrant` — 2

`on` sets the FR-D2 toggle for `hydrant_expire_s` (default 14400 s). `on` while set restarts
the timer. `off` clears it, and is `ignored` while it isn't set. Either is `rejected` with `disabled` while `droplet`
is `off`. A restart clears the toggle.

### 4.6 `cmd/config` — 1B

```json
{"schema": 1, "values": {"uv_warmup_timeout_s": 360, "valve_dwell_s": 45}}
```

- `schema` must equal the device's schema version, else `rejected` with `schema_mismatch`.
- `values` holds one or more keys. **All are validated before any is applied**; one bad key
  rejects the whole message (FR-A5). The reason names it: `out_of_range: valve_dwell_s`.
- A key that isn't in the table below is `unknown_value`. That includes every operating setting (§4.6a).
  Numbers are JSON numbers, and the boolean keys are JSON booleans. Real values are rounded to
  six decimal places.
- If every value is already in force, the result is `ignored` and nothing is written to flash.
- Accepted values persist to NVS through FW-02's throttled commit.
- **No key can disable a latch, a debounce, the interlock or the panel-only clear.** Ranges
  keep every protective timer inside safe bounds.

| Key | Unit | Default | Range | Phase | Source |
|---|---|---|---|---|---|
| `uv_warmup_timeout_s` | s | 300 | 60–900 | 1B | FR-UV3 |
| `uv_min_on_s` | s | 900 | 0–3600 | 1B | FR-UV4 |
| `uv_min_off_s` | s | 300 | 60–3600 | 1B | FR-UV4 |
| `uv_sense_settle_s` | s | 5 | 2–60 | 1B | FR-UV8 |
| `interlock_test_s` | s | 10 | 2–10 | 1A | FR-UV9. 10 s is the approved maximum (D38) |
| `lamp_warn_d` | d | 335 | 30–730 | 1B | FR-UV5 |
| `lamp_alarm_d` | d | 365 | 30–730, ≥ `lamp_warn_d` | 1B | FR-UV5 |
| `valve_dwell_s` | s | 30 | 10–600 | 1B | FR-V6 |
| `valve_min_open_s` | s | 60 | 60–600 | 1B | FR-V10 |
| `valve_fault_debounce_s` | s | 5 | 2–30 | 1B | FR-V7 |
| `away_stale_s` | s | 1800 | 900–7200 | 1B | §4.3 |
| `p_window_s` | s | 10 | 2–60 | 1B | FR-P5 |
| `p_deadband_psi` | psi | 0.5 | 0.1–5 | 1B | FR-P8 |
| `p_autozero_dwell_s` | s | 60 | 30–600 | 1B | FR-P7 |
| `p_autozero_stale_dwell_s` | s | 180 | 60–1800 | 1B | FR-P7 |
| `p_autozero_n` | count | 20 | 5–100 | 1B | FR-P7 |
| `lp_warn_psi` | psi | 15 | 11–30, > `lp_alarm_psi` | 1B | FR-P9 |
| `lp_alarm_psi` | psi | 12 | 10–25 | 1B | FR-P9 |
| `lp_trip_debounce_s` | s | 60 | 10–600 | 1B | FR-P9 |
| `p_stable_band_psi` | psi | 0.5 | 0.2–3 | 1B | FR-P7 |
| `p_autozero_max_psi` | psi | 5 | 1–10 | 1B | FR-P7 |
| `lp_hold_s` | s | 1 | 1–30 | 1B | FR-P9 |
| `ai_frozen_s` | s | 10 | 5–300 | 1B | FR-P4 |
| `diag_raw` | boolean | false | — | 1B | FR-DX2, not persisted |
| `flow_deadband_gpm` | gpm | 0.05 | 0.01–0.5 | 2 | FR-FL4 |
| `qualify_min_gpm` | gpm | 1.0 | 0.2–5 | 2 | FR-FC2 |
| `pump_on_a` / `pump_off_a` | A | set at commissioning | 0.5–20, on > off | 2 | FR-WP2 |
| `pump_start_window_s` | s | 2 | 1–5 | 2 | FR-WP3 |
| `surge_end_ratio` | × | 1.5 | 1.1–3 | 2 | FR-WP3, surge end as a multiple of steady current |
| `pump_start_margin` | × | 2.0 | 1.2–5 | 2 | FR-WP4 |
| `pump_trend_n` | starts | 10 | 5–20 | 2 | FR-WP4 |
| `short_cycle_per_h` | /h | 10 | 2–60 | 2 | FR-WP7 |
| `short_cycle_min_s` | s | 30 | 5–300 | 2 | FR-WP7 |
| `dry_run_pct` | % | 60 | 20–95 | 2 | FR-WP8 |
| `max_run_s` | s | 900 | 120–3600 | 2 | FR-WP8 |
| `overload_ratio` | × | 1.4 | 1.1–3 | 2 | FR-WP9 |
| `ct_plaus_rise_psi` | psi | 15 | 5–40 | 2 | FR-WP11 |
| `ct_plaus_window_s` | s | 300 | 60–1800 | 2 | FR-WP11 |
| `mains_alert_s` | s | 45 | 20–300 | 2 | FR-PW2 |
| `mains_loss_delay_s` | s | 45 | 20–300 | 2 | FR-PW4 |
| `freeze_f` | °F | 40 | 32–60 | 2 | FR-T3 |
| `uv_chamber_high_f` | °F | unset, alert off | 70–160 | 2 | FR-T4 |
| `unmetered_debounce_s` | s | 15 | 10–120 | 2 | FR-D1 |
| `unmetered_alert_s` | s | 1200 | 300–7200 | 2 | FR-D3 |
| `unmetered_quiet_s` | s | 300 | 60–1800 | 2 | FR-D3, 01:00 to 06:00 only |
| `hydrant_expire_s` | s | 14400 | 900–43200 | 2 | FR-D2 |
| `decay_rate_psi_min` | psi/min | set at commissioning | 0.1–10 | 2 | FR-D4 |
| `buzzer` | boolean | false | — | 1B | FR-UI2 |

**Which feature a key belongs to** (§4.0a) decides only when its entity is offered (§6.2):
`pressure` has `p_*`, `lp_*` and `decay_rate_psi_min`; `pump` has `pump_*`, `surge_end_ratio`,
`short_cycle_*`, `dry_run_pct`, `max_run_s`, `overload_ratio` and `ct_plaus_*`; `mains` has
`mains_*`; `droplet` has `flow_deadband_gpm`, `qualify_min_gpm`, `unmetered_*` and
`hydrant_expire_s`; `temperature` has `freeze_f` and `uv_chamber_high_f`. The rest are always
offered, including `ai_frozen_s`, because three features share the module.

The PRD sets the defaults; the ranges, and the `surge_end_ratio` default, are this
contract's. **The ranges are frozen as v1** (revision 3). FW-02 enforces them. A bench or
site result that needs a different range changes it through a numbered contract revision,
recorded in the `docs/bench/` or `docs/commissioning/` file that found it. Calibration
constants (FR-C3, FR-C7, and the CT gain of FR-WP1), the device ID, the Droplet's prefix and network and broker credentials have no MQTT command at all:
they're set from the service console: `cal ...`, `pump gain <v_per_a> confirm` (default 0.473, 0.30 to 0.70),
and for the probes `cal tank|uv_chamber|pipe_air <r1> <r2> [<offset F>] confirm`. The operating settings have their own command (§4.6a).
`uv_chamber_high_f` has no default, and FW-24's alert stays off until it's set.

### 4.6a `cmd/setting` — 1A (FW-27)

One operating setting per message (FR-C1), kept apart from `cmd/config` so that a batch of thresholds
can't change how the system behaves.

```json
{"setting": "control_mode", "value": "auto"}
```

| `setting` | `value` | Reported in |
|---|---|---|
| `control_mode` | `manual` \| `auto` | `state/health.control_mode` |
| `uv_reset` | `off` \| `hold` | `state/health.reset` |
| `valve_reset` | `close` \| `reopen` \| `hold` | `state/health.reset` |
| `feature.<name>` | `off` \| `observe` \| `on` | `state/health.features` |
| `spare.<name>` | `enable` \| `disable` | `state/spare.enabled` |
| `alert.<id>` | `log_only` \| `notify` \| `default` | `state/health.alerts[].log_only`, while listed |

- Any other name or value is `unknown_value`. `alert.<id>` for a safety alert is `rejected` with
  `requires_panel`.
- `ignored` if already in force. Each accepted change is an event in the ring (FR-A2).
- **HA confirms before it sends one.** Firmware can't, so nothing here may clear a latch, lift a panel
  hold or bypass the interlock.
- **`cmd/setting` and `cmd/system` must not be retained.** A retained one would repeat at every
  reconnect, so firmware rejects it with `retained`.

### 4.7 Validation and rejection codes

Every `cmd/*` message is checked in this order, and the first failure rejects it whole:

| Step | Check | Code on failure |
|---|---|---|
| 1 | Size within the §1.2 limit | `too_large` |
| 2 | Bare-string topics: exact, case-sensitive match to a listed payload. JSON topics: a valid JSON object | `malformed` |
| 3 | Every required field present and of the right type | `malformed` |
| 4 | `cmd/config` schema matches. Before the values, because another schema's keys and ranges may differ | `schema_mismatch` |
| 5 | Enum values and `cmd/config` keys listed. Unknown JSON fields elsewhere are ignored, not rejected | `unknown_value` |
| 6 | Numbers in range, and cross-key rules hold | `out_of_range` |
| 7 | The action isn't forbidden: a safety ack, turning something on while the panel is locked, an open the interlock refuses, an `auto` in `manual` control mode, a disabled spare relay, or `cmd/hydrant` while `droplet` is `off` | `requires_panel`, `panel_locked`, `interlock`, `control_mode`, `disabled` |

Before step 1, a retained `cmd/system` or `cmd/setting` is `rejected` with `retained`.

A command that arrives faster than the controller can take it is `rejected` with `busy`.

A rejected command changes nothing and is logged (FR-A5) and reported on `event/command`.
A command for a later phase's topic or action is `rejected` with `unknown_value` until that
phase ships.

---

## 5. Alerts

### 5.1 Alert record

Defined once here, used by FW-04's registry, `state/health.alerts`, the display (FR-UI2)
and HA notifications.

| Field | Type | Meaning |
|---|---|---|
| `id` | string | Stable ID from §5.4. Never reused for a different meaning |
| `class` | `safety` \| `info` | `safety`: cleared only at the panel (FR-D7, FR-A6). `info`: acknowledged from HA or the panel |
| `severity` | `warning` \| `alarm` | Every safety alert is `alarm` |
| `active` | boolean | The condition holds now |
| `acked` | boolean | Acknowledged (info) or cleared at the panel (safety) |
| `log_only` | boolean | Computed and listed but not notified, and not counted in the roll-up. True while a feature the alert needs is at `observe` (§4.0a), or by the alert's own setting |
| `raised_ts` | string or `null` | Wall-clock time of the first raise in this record |
| `raised_uptime_s` | integer | Monotonic time of that raise. With `boot_reason`, places the event when `raised_ts` is `null` |
| `last_ts` | string or `null` | Wall-clock time of the latest raise |
| `count` | integer | Raises folded into this record by rate limiting (§5.2) |
| `reason` | string, ≤ 63 bytes | Human-readable cause with the key value, such as `"P1 11.4 psi, below 12.0"` |

**The log-only setting** (FR-C8) is one per info alert: `log_only`, `notify`, or the catalog's
default (§5.4). It's persisted, and set with `cmd/setting` (§4.6a) or the service
console. A safety alert has none and is always notified. Turning log-only off for an alert that
is listed, active and unacked notifies then.

### 5.2 Life cycle

- **Raise.** A module raises an alert by ID when its condition starts. If a record with that
  ID is already listed, the raise updates `active`, `last_ts`, `count` and `reason`, and
  doesn't notify again (FR-D7 rate limit). A severity rise (warning to alarm) does notify.
- **Resolve.** The module reports when the condition ends. `active` becomes false. The
  record stays listed: alerts are latched (FR-D7).
- **Acknowledge (info).** From `cmd/service` or the panel. A record that is acked and no
  longer active leaves the list. An acked record that is still active stays listed, and
  doesn't notify again.
- **Clear (safety).** Only the panel's confirm-guarded clear (FR-UI3). The interlock owns
  the latch and persists it (FR-UV7, FW-02); the registry mirrors it. A panel clear resets
  the interlock latch, and the interlock then resolves and acks the alert. If the condition
  is still present after the clear, the interlock raises it again as a new record. If a write of
  the latch or the clear fails, firmware retries it and raises `save_failed` (FR-UV7).
- **Withdraw (info).** When a feature the alert needs goes to `off`, its record leaves the list,
  acked or not. A safety record is never withdrawn.
- **Reboot.** Safety records are rebuilt at boot from the persisted latches, with `raised_ts`
  restored. Info records don't survive reboot; a condition still present raises again.

### 5.3 Roll-up (FR-D6)

Ignoring `log_only` records:

- **`fault`** if any listed record is `safety`, or is an unacked `alarm`, active or not.
- **`attention`** if any listed record is otherwise present (a `warning`, or an acked alarm
  still active).
- **`ok`** otherwise.

`reason` comes from the first record in the list order of §3.1. For a safety record it ends
with `". Clear at the panel"`.

### 5.4 Alert catalog

| ID | Class | Severity | Phase | Source | Raised when |
|---|---|---|---|---|---|
| `uv_fault` | safety | alarm | 1A | FR-UV6, FR-UV3 | UV on, warm-up over (or timed out), DI 2 not ready |
| `uv_sense_fault` | safety | alarm | 1A | FR-UV8 | DI 2 reads ready with UV off past the settle time |
| `valve_circuit_fault` | safety | alarm | 1A | FR-V7, R-LEGACY-3 | Relay 1 on, UV ready, no 12 V at the valve past the debounce |
| `valve_branch_fault` | safety | alarm | 1A | FR-V8 | DI 5 dead |
| `interlock_fault` | safety | alarm | 1A | FR-UV9 | The interlock test failed: 12 V still at the valve `interlock_test_s` after UV went off (FW-27) |
| `lamp_age` | info | warning → alarm | 1A | FR-UV5 | Lamp days past `lamp_warn_d`, then `lamp_alarm_d` |
| `unexpected_reset` | info | warning → alarm | 1A | FR-A4, FR-A8 | Boot reason is `watchdog`, `panic` or `brownout`. An alarm if the crash-loop guard turned the relays off |
| `valve_close_unconfirmed` | info | warning | 1A | FR-V10 | The valve lost power before `valve_min_open_s`, so it may not have closed fully. Resolves once it has been powered for the full minimum |
| `config_reset` | info | warning | 1A | FR-C2 | Config schema mismatch or a flash read error forced defaults, or the saved on/off and panel lock couldn't be read, or are missing though the unit has saved something else (FR-A10) |
| `save_failed` | info | warning | 1A | FR-A10, FR-UV7 | Three writes in a row of the on/off and panel lock, or of the safety latches, failed, about 15 s after the first. A power cut may undo the latest change, lose a latched fault or bring back a cleared one. `reason` says which, with latches first. If it changes, the alert is raised again, even if the last one was acknowledged. Resolves once neither record has three failures in a row; firmware keeps trying, at least every 5 min |
| `pressure_sensor_p1` | info | alarm | 1B | FR-P4 | P1 `open_or_short_low` or `short_high` |
| `pressure_sensor_p2` | info | warning | 1B | FR-P4 | P2 `open_or_short_low` or `short_high` |
| `transducer_rail` | info | alarm | 1B | FR-P4 | Rail outside 4.5–5.5 V > 1 s |
| `modbus_comm` | info | alarm | 1B | FR-P4, RISK-14 | Waveshare reads failing > 1 s, or every channel unchanged for `ai_frozen_s` |
| `low_pressure` | info | warning → alarm | 1B | FR-P9 | P1 below `lp_warn_psi`, then `lp_alarm_psi` |
| `pressure_switch_tripped` | info | alarm | 1B | FR-P9 | P1 below cutoff, no pump current, past the debounce |
| `ct_fault` | info | alarm | 2 | FR-WP11 | CT implausible |
| `pump_start_degraded` | info | warning | 2 → 3 | FR-WP4 | Start duration or surges past the baseline |
| `pump_short_cycle` | info | warning | 2 → 3 | FR-WP7 | |
| `pump_dry_run` | info | alarm | 2 → 3 | FR-WP8 | |
| `pump_overload` | info | alarm | 2 → 3 | FR-WP9 | |
| `generator_fail` | info | alarm | 2 | FR-PW2 | Mains absent past `mains_alert_s` |
| `mains_loss_shutdown` | info | alarm | 2 | FR-PW4 | Mains absent past `mains_loss_delay_s`: valve closed, UV off. At `observe` it's log-only and its `reason` says nothing was closed |
| `freeze_risk` | info | alarm | 2 | FR-T3 | Tank or pipe-air probe below `freeze_f`. The reason names the probe. Raised after 30 s, resolved after 60 s, 2 °F of hysteresis |
| `uv_chamber_hot` | info | warning | 2 | FR-T4 | UV chamber above `uv_chamber_high_f`, once that's set. Same delays and hysteresis |
| `temp_probe` | info | warning | 2 | FR-T2 | A probe reads open or shorted. The reason names it. Same delays |
| `unmetered_draw` | info | warning | 2 → 3 | FR-D3 | Escalation conditions |
| `pressure_decay` | info | warning | 2 → 3 | FR-D4 | |
| `away_decay` | info | warning | 2 → 3 | FR-D5 | Exceeds the commissioning baseline |

"2 → 3" means log-only in Phase 2 and notified from Phase 3 (§12, RISK-6).

**Features each alert needs** (§4.0a). An alert not listed here is always active. With several,
it's raised when all are at least `observe`, and notified when all are `on` (FR-C8).

| Feature | Alerts |
|---|---|
| `pressure` | `pressure_sensor_p1`, `pressure_sensor_p2`, `low_pressure`, `pressure_switch_tripped`, `away_decay` |
| `pump` | `pump_start_degraded`, `pump_short_cycle`, `pump_dry_run`, `pump_overload` |
| `pump` and `pressure` | `ct_fault` |
| `pump` and `droplet` | `unmetered_draw` |
| `pressure` and `droplet` | `pressure_decay` |
| `mains` | `generator_fail`, `mains_loss_shutdown` |
| `temperature` | `freeze_risk`, `temp_probe`, `uv_chamber_hot` |
| **Any** of `pressure` and `temperature` | `transducer_rail` |
| **Any** of `pressure`, `pump` and `temperature` | `modbus_comm` |

The last two report hardware that several features share, so one feature at `on` is enough to
notify.

FR-D7 says latched safety faults (§5.4, §5.5) need the panel, so the low-pressure alarm is
`info`: HA can acknowledge it, even though FR-P9 calls it latched.

### 5.5 Module interface — sketch for FW-04

The original sketch, kept for the design notes. The code is `firmware/src/logic/alerts.h`
(FW-04), which adds `rollupReason`, `notifySeq`, `changeSeq`, `setLogOnly` and
`forceAlertPage` (FR-UI2).
It keeps the split: **FW-03 and other producers see only `AlertSink`**, so they can be built
and tested against a fake before FW-04 lands. The time type is FW-02's.

```cpp
// Arduino-free; builds under env:native (FR-DX4).
namespace aqualink::alerts {

enum class AlertId : uint8_t {
  // 1A
  UvFault, UvSenseFault, ValveCircuitFault, ValveBranchFault,
  LampAge, UnexpectedReset, ConfigReset,
  // 1B
  PressureSensorP1, PressureSensorP2, TransducerRail, ModbusComm,
  LowPressure, PressureSwitchTripped,
  // 2
  CtFault, PumpStartDegraded, PumpShortCycle, PumpDryRun, PumpOverload,
  GeneratorFail, MainsLossShutdown, FreezeRisk, UnmeteredDraw, PressureDecay, AwayDecay,
  Count
};

enum class AlertClass : uint8_t { Safety, Info };
enum class Severity   : uint8_t { Warning, Alarm };
enum class Rollup     : uint8_t { Ok, Attention, Fault };
enum class AckSource  : uint8_t { Panel, Remote };
enum class AckResult  : uint8_t { Ok, NotListed, RequiresPanel };

struct Now {                 // from FW-02's time source
  uint32_t mono_s;           // monotonic, never steps
  int64_t  unix_s;           // 0 = wall clock unknown
};

// Static facts per ID: wire string, class, default severity, phase, log-only.
struct AlertInfo {
  const char* wire_id;       // "uv_fault"
  AlertClass  cls;
  Severity    default_severity;
  bool        log_only;      // true for the Phase 2 log-only set
};
const AlertInfo& info(AlertId id);

struct AlertRecord {
  AlertId  id;
  Severity severity;
  bool     active;
  bool     acked;
  uint32_t raised_mono_s;
  int64_t  raised_unix_s;    // 0 = unknown
  int64_t  last_unix_s;
  uint16_t count;
  char     reason[64];
};

// What producers (interlock, pressure, pump, power, diagnostics) depend on.
class AlertSink {
 public:
  virtual ~AlertSink() = default;
  virtual void raise(AlertId id, Severity sev, const char* reason, Now now) = 0;
  virtual void resolve(AlertId id, Now now) = 0;
  // Called by the interlock only, after the panel clear resets its own latch.
  virtual void clearSafety(AlertId id, Now now) = 0;
};

// FW-04's registry. Owned by the logic task; comms and ui read snapshots.
class AlertRegistry : public AlertSink {
 public:
  // Remote acks of a Safety alert return RequiresPanel and change nothing (FR-A6).
  AckResult ack(AlertId id, AckSource src, Now now);
  size_t    ackAllInfo(AckSource src, Now now);
  Rollup    rollup() const;
  // Listed records, ordered per contract §3.1; returns the total listed.
  size_t    snapshot(AlertRecord* out, size_t max) const;
  // Re-list a persisted safety latch at boot (§5.2).
  void      restoreSafety(AlertId id, int64_t raised_unix_s, Now now);
};

}  // namespace aqualink::alerts
```

`clearSafety` is on `AlertSink` so that the interlock, which owns the latch, is the only
caller. The comms module holds an `AlertRegistry&` for `ack` and `snapshot` but never calls
`clearSafety`. FW-04's tests check that `ack(id, AckSource::Remote, …)` can't remove a safety
record.

---

## 6. Home Assistant discovery

### 6.1 Payload

**Device-based Discovery**, retained, in one message per group of entities, at
`homeassistant/device/<device_id>/<group>/config` (HA 2024.11 and later; production runs 2026.12). Each
message holds the device, the origin, shared availability, and its group's components in `cmps`. All carry the same
`dev`, so every entity is under one device (§8.1).

| Group | Entities | Offered |
|---|---|---|
| `system` | Health, water system, features, memory, link, spare relays and inputs | Always; a spare while it's enabled |
| `water` | UV, lamp, valve, pump on/off | Always |
| `settings` | `set_*`, and the `cfg_*` keys of no feature | Always |
| `pressure`, `pump`, `mains`, `droplet`, `temperature` | The feature's own, and its `cfg_*` keys (§4.6) | While the feature isn't `off` |

- **Size.** Each message is under 16 KB with the longest device ID and everything offered; a host test checks it.
- **Pace.** Firmware sends the next message when the broker has acknowledged the last, so only one is in memory. It
  republishes every state once the last is acknowledged, for the entities that are new.
- **An entity stays in its group.** Its group is part of how HA identifies the message it came from, so moving it to
  another needs §6.1a's steps again.

```json
{
  "dev": {
    "ids": ["aqualink_<device_id>"],
    "name": "AquaLink",
    "mf": "M5Stack",
    "mdl": "StamPLC + StamPLC AC",
    "sw": "<fw>",
    "cu": "http://<ip>/"
  },
  "o": {"name": "aqualink-fw", "sw": "<fw>"},
  "avty_t": "aqualink/<device_id>/status",
  "cmps": {
    "valve_state": {
      "p": "sensor",
      "uniq_id": "<device_id>_valve_state",
      "name": "Valve state",
      "dev_cla": "enum",
      "ops": ["open", "closed", "fault"],
      "stat_t": "aqualink/<device_id>/state/valve",
      "val_tpl": "{{ value_json.state }}"
    }
  }
}
```

- `cu` is set only if firmware serves a page; otherwise it's omitted.
- `uniq_id` is `<device_id>_<key>` with the key from §6.2. Entity IDs follow from the name.
- Templates read a field that may be `null`; for a `sensor`, a `null` shows as unknown. For
  a `binary_sensor`, the template returns `None` for `null` so HA shows unknown, not off.
- To remove a component, republish with it reduced to `{"p": "<platform>"}`, per HA's
  device Discovery rules.
- **Grouping doesn't change an entity.** `uniq_id` has no group in it, so entity IDs, names and history carry over.
- **Feature entities** (§4.0a). While a feature is `off`, each of its components is sent in that
  reduced form, which removes any HA had and is harmless if it had none. Firmware republishes
  Discovery whenever a feature setting changes.

### 6.1a Moving from the single message, and back

Before revision 18 every component was in one message at `homeassistant/device/<device_id>/config`. HA refuses a
second entity with the same `uniq_id`, so an entity has to leave its old topic before the new one offers it. An
empty payload would do that but also delete its registry entry, with any rename. HA's marker
`{"migrate_discovery": true}` unloads the entities and keeps their entries.

**HA documents the marker for moves between single-component and device messages,** not between two device
messages. That it works here is read from the source of 2026.12.3 (`components/mqtt/discovery.py` and `entity.py`),
and hasn't been tried on a live HA.

**On every connection** firmware:

1. Publishes the marker, retained, to the old topic. It replaces the old message there. HA ignores it when it has no
   entities from that topic, so repeating it is harmless, and it's left in place.
2. Waits 5 s after the broker's acknowledgment, because HA unloads the entities in the background.
3. Publishes the groups in order, then every state.

On an HA birth or a changed setting it publishes only the groups and the states.

| Case | Result |
|---|---|
| First connection after the update | The entities are unavailable for about 6 s, then return with the same entity IDs. The first `event/outage` can come before `last_outage` is back, so that sensor may miss it |
| The link drops after the marker, or partway through the groups | What was sent stays. The rest are unavailable until the next connection, which starts again at step 1 |
| HA restarts at any point | It reads the retained marker, which does nothing, and the groups that were sent |
| HA was down during the update | The same: it never sees the old message |
| The ACL line is missing | The broker drops the groups without an error, so the entities stay unavailable. Their registry entries are kept. Add the line, restart the broker app, and they return on the reconnect |

**Going back to firmware from before revision 18** (`70ac761` or older). It publishes the single message and knows
nothing of the groups, so take the groups away first:

1. Just before restarting into the old firmware, publish `{"migrate_discovery": true}`, retained, to all eight
   `homeassistant/device/<device_id>/<group>/config` topics, as an HA user. Don't restart HA in between: the current
   firmware would publish the groups again.
2. Start the old firmware. It replaces the marker on the old topic with its full message, and the entities return.
3. Publish an empty retained payload to the same eight topics, to clear them from the broker.

If the old firmware connected before step 1, HA has refused its duplicates. Do steps 1 and 3, then restart HA. A failed
trial boot (FR-C5) needs none of this: that image never reached the broker, so it published nothing.

### 6.2 Entity list

`R/O` marks entities with no command topic. Every latched-fault entity is read-only
(FR-M3). Category `diag` means `ent_cat: diagnostic`.

| Key | Platform | Class / unit | Topic, field | Command | Phase | Notes |
|---|---|---|---|---|---|---|
| `health` | sensor | enum | `state/health` `rollup` | R/O | 1A | `json_attr_t` = `state/health`, template returns `alerts`, so automations see the list |
| `health_reason` | sensor | — | `state/health` `reason` | R/O | 1A | |
| `alert_count` | sensor | — | `state/health` `alert_count` | R/O | 1A | |
| `control_mode` | sensor | enum | `state/health` `control_mode` | R/O | 1A | §4.0 |
| `system` | switch | — | `state/system` `on` | `cmd/system` `on` / `off` | 1A | FW-27. `json_attr_t` = `state/system`, so HA has the hold, `planned` and the timer |
| `system_phase` | sensor | enum | `state/system` `phase` | R/O | 1A | FW-27 |
| `interlock_test` | sensor | enum | `state/system` `interlock_test.result` | R/O | 1A | FW-27. `json_attr_t` = `interlock_test` |
| `interlock_fault` | binary_sensor | `problem` | `state/health` `alerts` has `interlock_fault` | R/O | 1A | FW-27, FR-M3 |
| `uv_off_reason` | sensor | enum | `state/uv` `off_reason` | R/O | 1A | FW-27. diag |
| `set_control_mode`, `set_uv_reset`, `set_valve_reset` | select | — | As §4.6a | `cmd/setting` | 1A | FW-27. `ent_cat: config` |
| `set_feature_<name>` | select | — | `state/health` `features.<name>` | `cmd/setting` | 1A | FW-27. `ent_cat: config`, always offered |
| `set_spare_<name>` | switch | — | `state/spare` `enabled` | `cmd/setting` | 1A | FW-27. `ent_cat: config`, always offered |
| `uv_enable` | switch | — | `state/uv` `mode` (`on` or `auto` = ON) | `cmd/uv` `on` / `off` | 1A | FR-M2 "switch for UV power". `on` works in both control modes |
| `uv_power` | binary_sensor | `power` | `state/uv` `power` | R/O | 1A | The relay, as opposed to the mode |
| `uv_state` | sensor | enum | `state/uv` `state` | R/O | 1A | |
| `uv_ready` | binary_sensor | — | `state/uv` `ready` | R/O | 1A | FR-M2 |
| `uv_fault` | binary_sensor | `problem` | `state/uv` `fault_latched` | R/O | 1A | FR-M3 |
| `uv_sense_fault` | binary_sensor | `problem` | `state/uv` `sense_fault_latched` | R/O | 1A | FR-M3 |
| `lamp_hours` | sensor | `duration` / h | `state/uv` `lamp_h` | R/O | 1A | `state_class: total_increasing` |
| `lamp_days` | sensor | `duration` / d | `state/uv` `lamp_d` | R/O | 1A | |
| `lamp_replaced_at` | sensor | `timestamp` | `state/uv` `lamp_replaced_ts` | R/O | 1A | |
| `lamp_starts` | sensor | — | `state/uv` `lamp_starts` | R/O | 1A | `state_class: total`. Resets on `lamp_replaced` |
| `lamp_replaced` | button | — | — | `cmd/service` `{"action":"lamp_replaced"}` | 1A | FR-M2 service button |
| `valve_enable` | switch | — | `state/valve` `mode` (`open_request` or `auto` = ON) | `cmd/valve` `open_request` / `closed` | 1A | The manual on/off, as the Zen17 is today. Shows OFF again after a protective close |
| `valve_mode` | select | — | `state/valve` `mode` | `cmd/valve` `auto` / `closed` | 1A | Only useful in `auto` control mode; HA may hide it |
| `valve_open` | binary_sensor | `opening` | `state/valve` `state == "open"` | R/O | 1A | FR-M2 |
| `valve_state` | sensor | enum | `state/valve` `state` | R/O | 1A | |
| `valve_closed_reason` | sensor | enum | `state/valve` `closed_reason` | R/O | 1A | |
| `valve_circuit_fault` | binary_sensor | `problem` | `state/valve` `circuit_fault_latched` | R/O | 1A | FR-M3 |
| `valve_branch_fault` | binary_sensor | `problem` | `state/valve` `branch_fault_latched` | R/O | 1A | FR-M3 |
| `valve_12v` | binary_sensor | `power` | `state/valve` `v12` | R/O | 1A | diag |
| `valve_branch` | binary_sensor | `power` | `state/valve` `branch` | R/O | 1A | diag |
| `pump_running` | binary_sensor | `running` | `state/pump` `running` | R/O | 1A | FR-M2 |
| `ack_info_alerts` | button | — | — | `cmd/service` `{"action":"ack_info_alerts"}` | 1A | Individual acks go through `mqtt.publish` from HA scripts |
| `away_effective` | sensor | enum | `state/health` `away.effective` | R/O | 1A | diag |
| `wifi_rssi` | sensor | `signal_strength` / dBm | `state/health` `device.wifi_rssi` | R/O | 1A | diag |
| `heap_free` | sensor | `data_size` / B | `state/health` `memory.free_b` | R/O | 1A | diag; `state_class: measurement` |
| `heap_min` | sensor | `data_size` / B | `state/health` `memory.min_free_b` | R/O | 1A | diag; `state_class: measurement` |
| `heap_largest` | sensor | `data_size` / B | `state/health` `memory.largest_block_b` | R/O | 1A | diag; `state_class: measurement` |
| `feature_<name>` | sensor | enum | `state/health` `features.<name>` | R/O | 1A | diag. One per feature, offered whatever its setting |
| `relay2` / `relay3` / `relay4` | switch | — | `state/spare` `relay2` / `relay3` / `relay4` | `cmd/relay2` / `cmd/relay3` / `cmd/relay4` `on` / `off` | 1A | FW-26. Only while enabled |
| `input6` / `input7` / `input8` | binary_sensor | — | `state/spare` `input6` / `input7` / `input8` | R/O | 1A | FW-26. Only while enabled |
| `last_command` | sensor | — | `event/command` `result` | R/O | 1A | diag; `json_attr_t` = `event/command` |
| `last_outage` | sensor | `duration` / s | `event/outage` `duration_s` | R/O | 1A | diag; `json_attr_t` = `event/outage` |
| `p1` / `p2` | sensor | `pressure` / psi | `state/pressure` `p1.psi` / `p2.psi` | R/O | 1B | `state_class: measurement` |
| `dp` | sensor | `pressure` / psi | `state/pressure` `dp_psi` | R/O | 1B | |
| `dp_offset` | sensor | `pressure` / psi | `state/pressure` `dp_offset_psi` | R/O | 1B | diag |
| `p1_valid` / `p2_valid` | binary_sensor | — | `state/pressure` `p1.valid` / `p2.valid` | R/O | 1B | diag |
| `rail` | sensor | `voltage` / V | `state/pressure` `rail_v` | R/O | 1B | diag |
| `low_pressure` | sensor | enum | `state/anomaly` `low_pressure` | R/O | 1B | |
| `cfg_<key>` | number | per §4.6 | `state/config` `values.<key>` | `cmd/config` | 1B | FR-M2. One per numeric §4.6 key, `ent_cat: config`; a command template wraps the value in the §4.6 envelope. A feature's keys are offered only while it isn't `off`. The boolean keys have no entity |
| `pump_current` | sensor | `current` / A | `state/pump` `current_a` | R/O | 2 | |
| `ct_valid` | binary_sensor | — | `state/pump` `ct_valid` | R/O | 2 | diag |
| `pump_cycles_today` | sensor | — | `state/pump` `cycles_today` | R/O | 2 | `state_class: total_increasing` |
| `pump_cycles_per_h` | sensor | — | `state/pump` `cycles_per_h` | R/O | 2 | |
| `pump_run_hours` | sensor | `duration` / h | `state/pump` `run_h_total` | R/O | 2 | `total_increasing` |
| `pump_starts` | sensor | — | `state/pump` `starts_total` | R/O | 2 | `total_increasing` |
| `pump_duty` | sensor | % | `state/pump` `duty_pct` | R/O | 2 | |
| `pump_surge_peak` | sensor | `current` / A | `state/pump` `last_start.surge_peak_a` | R/O | 2 | `state_class: measurement`; `json_attr_t` = `last_start` |
| `pump_surge_duration` | sensor | `duration` / ms | `state/pump` `last_start.surge_ms` | R/O | 2 | `state_class: measurement` |
| `pump_steady_current` | sensor | `current` / A | `state/pump` `last_cycle.steady_a` | R/O | 2 | `state_class: measurement`; `json_attr_t` = `last_cycle` |
| `pump_steady_deviation` | sensor | `current` / A | `state/pump` `last_cycle.steady_dev_a` | R/O | 2 | `state_class: measurement` |
| `pump_baseline` | sensor | — | `state/pump` `baseline.cycles_learned` | R/O | 2 | diag; `json_attr_t` = `baseline` |
| `mains` | binary_sensor | `power` | `state/power` `mains` | R/O | 2 | FR-M2 |
| `mains_loss_shutdown` | binary_sensor | `problem` | `state/power` `mains_loss_shutdown` | R/O | 2 | |
| `ride_through` | sensor | `duration` / s | `state/power` `last_ride_through_s` | R/O | 2 | |
| `enclosure_temp` | sensor | `temperature` / °F | `state/power` `enclosure_f` | R/O | 2 | |
| `supply_voltage` | sensor | `voltage` / V | `state/power` `vin_v` | R/O | 2 | diag |
| `tank_temp` | sensor | `temperature` / °F | `state/temperature` `tank_f` | R/O | 2 | `state_class: measurement` |
| `uv_chamber_temp` | sensor | `temperature` / °F | `state/temperature` `uv_chamber_f` | R/O | 2 | `state_class: measurement` |
| `pipe_air_temp` | sensor | `temperature` / °F | `state/temperature` `pipe_air_f` | R/O | 2 | `state_class: measurement` |
| `unmetered_draw` | binary_sensor | — | `state/anomaly` `unmetered_draw` | R/O | 2 | FR-M2 |
| `hydrant` | binary_sensor | — | `state/anomaly` `hydrant` | R/O | 2 | |
| `hydrant_on` | button | — | — | `cmd/hydrant` `on` | 2 | FR-M2 "button for hydrant toggle" |
| `hydrant_off` | button | — | — | `cmd/hydrant` `off` | 2 | |
| `decay_rate` | sensor | psi/min | `state/anomaly` `decay_psi_min` | R/O | 2 | |
| `droplet_fresh` | binary_sensor | `connectivity` | `state/anomaly` `droplet.fresh` | R/O | 2 | diag |
| `filter_replaced` | button | — | — | `cmd/service` `{"action":"filter_replaced"}` | 2 | |
| `reset_baseline_<target>` | button | — | — | `cmd/service` `reset_baseline` | 2 | One per target, `ent_cat: config` |

No entity sends anything that clears a safety latch, and no `button` exists for it.

---

## 7. Open items

All are closed. Item 7 belongs to IF-02 and changes no topic or payload.

1. ~~**Guided away shutdown and return (FR-HA3, FR-HA4).**~~ Decided 2026-12-06: kept, and
   run by HA as scripts through the ordinary commands, with each step confirmed in HA. No
   `cmd/service` actions are needed. Revised 2026-12-22: the scripts send `cmd/system` (§4.2b). The panel keeps its own shutdown and enable (FR-UI4).
2. ~~**Boot and mains-loss recovery in `manual` (§4.0).**~~ Decided 2026-12-06: UV and the valve
   both wait for a command. Revised 2026-12-19: a warm reset follows FR-A8 instead.
3. ~~**Config ranges** in §4.6.~~ Decided 2026-12-07: frozen as v1, and changed only
   through a numbered revision.
4. ~~**Phase 3 fast-path pump data.**~~ Decided: it goes in `state/pump.ext` (§3.4), not a
   new topic.
5. ~~**MQTT client.**~~ Decided 2026-12-07: espMqttClient 1.7.3 (§1.5).
6. ~~**Broker authentication.**~~ Decided 2026-12-07: its own user, an ACL, no TLS (§1.5).
7. **Outside this contract, owned by IF-02:** the outage-buffer store (D29) and the
   mounted-panel replacement for the serial console. The contract names neither, so neither
   choice changes a topic or payload.

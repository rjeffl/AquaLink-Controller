# AquaLink firmware

PlatformIO project for the M5Stack StamPLC. Layout follows PRD §7.1; each stub header
names the plan task that builds it.

```bash
pio run -e stamplc                                   # device image
pio run -e stamplc -t upload --upload-port <port>    # flash over USB (bench)
pio test -e native                                   # host tests (FR-DX4)
```

- `env:stamplc_bringup` is a bench-only USB serial tool (`src/bringup/`, BN-01, BN-02). It
  switches every relay directly, with no interlock or fault latch: flash it over USB only,
  never sign it for OTA, and flash `env:stamplc` back before the panel leaves the bench.
  `env:stamplc` excludes `src/bringup/`.
- `env:native` builds only the Arduino-free files in its `build_src_filter`. Pure logic
  goes there with a test under `test/`.
- `partitions.csv` has two OTA slots from the first image, because the table can only be
  changed over USB, which never happens as part of an OTA update.
- `THIRD-PARTY.md` records the GateLink board layer's source commit and license.
- `src/secrets.example.h` is the template for bench-provisioning credentials. Copy it to
  `src/secrets.h` (git-ignored). Credentials live in NVS; the build works without the file.

## Service console and OTA (FW-19)

The network console listens on TCP port 2323, one session at a time. It asks for the
console password, then takes the serial console's commands (`help` lists them). Three
wrong passwords lock it for 30 s, doubling to 15 min. It can't clear a latched safety
fault: only the panel's C button can.

```bash
nc <controller-ip> 2323
```

Set the console password first, over USB: `console password <password> confirm` (8 to
63 characters, no spaces). `secrets.h` can seed it on a first boot; the template's
`change-me` is never used.

OTA images are signed with ECDSA P-256. Make the key pair once, commit the public key it
writes to `src/service/ota_pubkey.h`, and flash that build over USB. A build without a
public key refuses every upload.

```bash
python3 scripts/ota_keygen.py      # private key to ~/.aqualink/ota_signing_key.pem
```

Each update:

```bash
pio run -e stamplc
python3 scripts/ota_upload.py <controller-ip>
```

The controller checks the signature before it switches slots, then reboots into the new
image on trial. The image marks itself good once it reaches the broker. If it doesn't
within 10 minutes, or it resets before then, the last good image boots. If the valve opened
less than `valve_min_open_s` ago, the reboot waits for the rest of it (FR-V10). An update ends in
a reboot, so treat it as a maintenance event. What happens to the water depends on the two
settings below.

## Panel screens (FW-28)

`ui/buttons` decides what a press does, `ui/display` turns the state into colored blocks, and `ui/paint` draws the
ones that changed. All three run on the host, so the screens can be checked without the board. This draws
them to image files, with the same code and fonts, and names any text that doesn't fit:

```
scripts/panel_preview.sh <out-dir>
```

The user guide's pictures come from it. macOS only, after a `pio run -e stamplc` has fetched the fonts and ArduinoJson.

## Warm resets (FW-23, FR-A8)

By default a reboot, panic or watchdog reset keeps UV powered, and the valve closes and then
reopens after about 30–40 s. Both go off, and in `manual` wait for a command, after a power
loss, a third crash within 10 minutes, the first update
from a build with another record version (before FW-26, say), or
anything else that makes the saved record doubtful. `status` gives the reason. The spare relays
(below) hold through any of these resets that keeps the record, whatever the two settings, and go
off with the rest otherwise.

```
reset show                            # the settings, used at the next reset
reset uv off|hold confirm
reset valve close|reopen|hold confirm
```

HA changes the same settings (contract §4.6a).

## Features, settings and memory (FW-25)

Five features, `pressure`, `pump`, `mains`, `droplet` and `temperature`, are each `off` (the
default), `observe` or `on` (FR-C8). `observe` measures and publishes without notifying. Only
`mains` at `on` can move a relay: it closes the valve and cuts UV on a mains loss. All five are built.
Only `pressure` has run on the bench so far.

```
feature show
feature <name> off|observe|on confirm
alert show                                     # each alert's setting, and what it does now
alert <id> log_only|notify|default confirm     # safety alerts always notify
memory show                                    # heap, and each task's lowest free stack
data reset confirm                             # before installation: calibration and lamp record
```

Features and alert settings can also be changed from HA (`cmd/setting`, contract §4.6a). Thresholds can too, through `cmd/config` or HA's number
entities (contract §4.6). `data reset` keeps every setting and never clears a latched fault.
`src/logic/features.h` says how a later task adds a feature's code.

## Pressure (FW-12)

`feature pressure observe confirm` starts the Waveshare's readings through the pressure pipeline.
P1, P2, ΔP, the rail and the low-pressure state then appear in HA and on the panel's overview and
sensors page. Nothing about pressure reaches the interlock. `pressure show` prints the live values, the
auto-zero offset and each channel's `volts`.

## Pressure calibration (FW-09, FR-C3)

Up to 8 points per channel, with volts and psi both rising. One point shifts the nominal line; two
or more set offset and span. `<volts>` is the transducer's output scaled to a 5.000 V supply:
5 × output ÷ supply, both measured at the same time. `pressure show` gives it for the present
pressure, so a point is that `volts` and the gauge's reading. A change clears the ΔP auto-zero history.

```
pressure show
cal show
cal p1|p2 <volts>:<psi> ... confirm
cal p1|p2 clear confirm
```

## Spare relays and inputs (FW-26)

K2–K4 and DI 6–8, each disabled until enabled here or from HA:

```
spare show
spare relay2|relay3|relay4|input6|input7|input8 enable|disable confirm
```

Once enabled, HA gets a switch or a sensor for it. The relays are switched only over MQTT
(`cmd/relay2` to `cmd/relay4`, `on` or `off`), and disabling one turns it off. No command can name
K1 or the AC relay, and nothing about a spare reaches the interlock. **Never wire a spare relay
into the valve branch or across the Viqua contact on the installed panel** (FR-A9).

## Capture and commissioning (FW-17)

A capture saves every Waveshare read to flash, 25 a second, for a set time. `pressure`, `pump` or `temperature` must not be `off`.

```
capture start 300                   # seconds, 5 to 1800; 300 if left out
capture stop
capture list
capture get <id>                    # CSV; scripts/capture_get.py saves it to a file
capture delete <id> confirm         # or `all`
commission pump                     # what's recorded; also `drawdown` and `decay`
commission pump start confirm       # clears it and records it afresh
```

## Event and log rings (FW-11)

Both are in the flash `storage` partition and survive reboots.

```
events show          # the last 50 events; `events show 200` or `events show all`
log show             # the same for log lines, info level and above
storage status       # sequence ranges, and anything dropped
```

Every event has a sequence number, so a jump in the numbers is a gap. `queue_dropped` counts
events lost before they got one.

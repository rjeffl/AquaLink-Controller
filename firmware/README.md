# AquaLink firmware

PlatformIO project for the M5Stack StamPLC. Layout follows PRD §7.1; each stub header
names the plan task that builds it.

```bash
pio run -e stamplc                                   # device image
pio run -e stamplc -t upload --upload-port <port>    # flash over USB (bench)
pio test -e native                                   # host tests (FR-DX4)
```

- `env:native` builds only the Arduino-free files in its `build_src_filter`. Pure logic
  goes there with a test under `test/`.
- `partitions.csv` has two OTA slots from the first image, because the table can only be
  changed over USB, which is unreachable once the panel is mounted.
- `THIRD-PARTY.md` records the GateLink board layer's source commit and license.
- `src/secrets.example.h` is the template for bench-provisioning credentials. Copy it to
  `src/secrets.h` (git-ignored). Credentials live in NVS; the build works without the file.

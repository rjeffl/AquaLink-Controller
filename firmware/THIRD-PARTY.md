# Third-party code in `firmware/`

## GateLink board layer

Copied by task FW-01 (PRD §4.5, D18). AquaLink takes no dependency on the source
repository, and the copies are free to diverge.

- **Source:** `LoRa-RAN/firmware/gatelink/src/`, commit
  `a20a71e82490ab19e17a367fe4731a5387f3a4b5` (2026-12-07)
- **Files:** `board_stamplc.h`, `board_stamplc.cpp`, `spi_bus.h`, `spi_bus.cpp` →
  `src/board/`. The radio and carrier pins became `src/board/board_pins.h`.
  `scripts/version.py` is adapted from GateLink's.
- **Changes at copy:** namespace `aqualink`; radio and carrier pins removed; the panel's
  180° rotation removed (BN-01 sets AquaLink's orientation); `board_show()` takes plain
  lines instead of GateLink's `PageText`; GateLink-specific citations trimmed.
- **License:** MIT

```
MIT License

Copyright (c) 2026 Robert J. Lee

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Libraries

The pinned versions are in `platformio.ini`. PRD §16 tracks their licenses.

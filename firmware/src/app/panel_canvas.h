// SPDX-License-Identifier: MIT
//
// ui::Canvas on the StamPLC's display. Task FW-28. The ui task only.
//
// A block is drawn into a 2-bit sprite (its two colors, and white) and sent in one piece under the
// SpiLock: about 11 ms for the largest, a confirm screen. The buffer is static, so nothing here
// uses the heap once the palette is made.

#pragma once

#include "ui/paint.h"

namespace aqualink::app {

ui::Canvas& panel_canvas();

}  // namespace aqualink::app

// SPDX-License-Identifier: MIT
//
// Draws the blocks of a Screen that changed (FR-UI1). Task FW-28.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). A Canvas holds one block off screen and sends it to
// the panel in one piece, so nothing flickers and the SPI bus is held for one block at a time.
// app/panel_canvas is the real one. scripts/panel_preview.cpp draws the same screens to image
// files with the same fonts.

#pragma once

#include <cstdint>

#include "ui/display.h"

namespace aqualink::ui {

enum class Ink : uint8_t { Bg, Fg, White, Lock };  // Lock: the padlock's yellow

class Canvas {
 public:
  virtual ~Canvas() = default;
  virtual void clearPanel() = 0;  // the whole panel, black
  // One block, filled with `bg`. Coordinates from here to end() are the block's own.
  virtual void begin(int16_t x, int16_t y, int16_t w, int16_t h, Color bg, Color fg) = 0;
  virtual void rect(int16_t x, int16_t y, int16_t w, int16_t h, Ink ink) = 0;  // filled
  virtual void disc(int16_t cx, int16_t cy, int16_t r, Ink ink) = 0;            // filled
  virtual void triangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2) = 0;
  virtual int16_t textWidth(Font f, const char* s) = 0;
  virtual void    text(Font f, const char* s, int16_t x, int16_t baseline) = 0;
  virtual void    end() = 0;  // to the panel
};

int16_t cap_height(Font f);

// Draws what differs from `*shown`, then copies `now` over it. `*first` draws everything, and
// is then false. Returns how many blocks it drew.
uint8_t paint(const Screen& now, Screen* shown, bool* first, Canvas* c);

}  // namespace aqualink::ui

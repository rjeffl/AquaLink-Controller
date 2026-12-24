// SPDX-License-Identifier: MIT
//
// The display behind ui::Canvas. Task FW-28.

#include "app/panel_canvas.h"

#include <M5StamPLC.h>

#include "board/spi_bus.h"

namespace aqualink::app {

namespace {

using ui::Color;
using ui::Font;

// Palette indexes in the sprite.
constexpr int kBg    = 0;
constexpr int kFg    = 1;
constexpr int kWhite = 2;
constexpr int kLock  = 3;

int index(ui::Ink ink) {
  switch (ink) {
    case ui::Ink::Bg:    return kBg;
    case ui::Ink::White: return kWhite;
    case ui::Ink::Lock:  return kLock;
    case ui::Ink::Fg:    break;
  }
  return kFg;
}

const lgfx::IFont* font(Font f) {
  switch (f) {
    case Font::Large:  return &fonts::FreeSansBold18pt7b;
    case Font::Medium: return &fonts::FreeSansBold12pt7b;
    case Font::Small:  return &fonts::FreeSansBold9pt7b;
    default:           return &fonts::FreeSans9pt7b;
  }
}

class StampCanvas : public ui::Canvas {
 public:
  void clearPanel() override {
    SpiLock lock;
    M5StamPLC.Display.fillScreen(TFT_BLACK);
  }

  void begin(int16_t x, int16_t y, int16_t w, int16_t h, Color bg, Color fg) override {
    x_ = x;
    y_ = y;
    if (w > ui::kWidth) w = ui::kWidth;
    if (h > ui::kHeight) h = ui::kHeight;
    sprite_.setBuffer(buffer_, w, h, 2);
    if (!palette_) {
      palette_ = sprite_.createPalette();
      sprite_.setTextDatum(textdatum_t::baseline_left);
      sprite_.setTextWrap(false);
    }
    sprite_.setPaletteColor(kBg, ui::rgb(bg));
    sprite_.setPaletteColor(kFg, ui::rgb(fg));
    sprite_.setPaletteColor(kWhite, ui::rgb(Color::White));
    sprite_.setPaletteColor(kLock, ui::rgb(Color::Yellow));
    sprite_.fillScreen(kBg);
    sprite_.setTextColor(kFg);
  }

  void rect(int16_t x, int16_t y, int16_t w, int16_t h, ui::Ink ink) override {
    sprite_.fillRect(x, y, w, h, index(ink));
  }
  void disc(int16_t cx, int16_t cy, int16_t r, ui::Ink ink) override {
    sprite_.fillCircle(cx, cy, r, index(ink));
  }
  void triangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2) override {
    sprite_.fillTriangle(x0, y0, x1, y1, x2, y2, kFg);
  }
  int16_t textWidth(Font f, const char* s) override {
    return static_cast<int16_t>(sprite_.textWidth(s, font(f)));
  }
  void text(Font f, const char* s, int16_t x, int16_t baseline) override {
    sprite_.drawString(s, x, baseline, font(f));
  }
  void end() override {
    SpiLock lock;
    sprite_.pushSprite(&M5StamPLC.Display, x_, y_);
  }

 private:
  // Rows are whole bytes, four pixels each.
  alignas(4) uint8_t buffer_[(ui::kWidth / 4) * ui::kHeight];
  M5Canvas sprite_;
  bool     palette_ = false;
  int16_t  x_       = 0;
  int16_t  y_       = 0;
};

}  // namespace

ui::Canvas& panel_canvas() {
  static StampCanvas c;  // made on first use, in the ui task
  return c;
}

}  // namespace aqualink::app

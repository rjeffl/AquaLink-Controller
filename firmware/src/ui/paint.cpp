// SPDX-License-Identifier: MIT
//
// Drawing (FR-UI1). Task FW-28. Arduino-free.

#include "ui/paint.h"

namespace aqualink::ui {

namespace {

constexpr int16_t kFrame  = 3;
constexpr int16_t kMargin = 8;  // the case covers the leftmost 6 pixels (GateLink bench)

void draw_icon(Icon icon, int16_t cx, int16_t cy, Canvas* c) {
  auto p = [](int v) { return static_cast<int16_t>(v); };
  switch (icon) {
    case Icon::Lamp:
      c->disc(cx, p(cy - 2), 9, Ink::Fg);
      c->rect(p(cx - 4), p(cy + 8), 9, 6, Ink::Fg);
      break;
    case Icon::Valve:
      c->triangle(p(cx - 14), p(cy - 6), cx, p(cy + 2), p(cx - 14), p(cy + 10));
      c->triangle(p(cx + 14), p(cy - 6), cx, p(cy + 2), p(cx + 14), p(cy + 10));
      c->rect(p(cx - 1), p(cy - 10), 3, 12, Ink::Fg);
      c->rect(p(cx - 7), p(cy - 11), 15, 3, Ink::Fg);
      break;
    case Icon::Pump:
      c->disc(cx, p(cy + 1), 12, Ink::Fg);
      c->disc(cx, p(cy + 1), 9, Ink::Bg);
      c->triangle(p(cx - 4), p(cy - 5), p(cx + 7), p(cy + 1), p(cx - 4), p(cy + 7));
      break;
    case Icon::None: break;
  }
}

constexpr int16_t kLockRoom = 24;  // each side, so that centered text stays centered
constexpr int16_t kLockDown = 20;

// Yellow on every page (FR-UI4). Black text means a bright background, where yellow would be lost,
// so there it gets a black patch.
void draw_lock(int16_t cx, bool patch, Canvas* c) {
  if (patch) c->rect(static_cast<int16_t>(cx - 11), 0, 22, kLockDown, Ink::Fg);
  c->disc(cx, 8, 6, Ink::Lock);
  c->disc(cx, 8, 3, patch ? Ink::Fg : Ink::Bg);
  c->rect(static_cast<int16_t>(cx - 7), 9, 15, 9, Ink::Lock);
}

void draw_block(const Block& b, Canvas* c) {
  c->begin(b.x, b.y, b.w, b.h, b.bg, b.fg);
  draw_icon(b.icon, static_cast<int16_t>(b.w / 2), b.icon_cy, c);
  if (b.lock) draw_lock(static_cast<int16_t>(b.w - 13), b.fg == Color::Black, c);
  // A wide block keeps clear of the case; a tile is already inset.
  const int16_t side = b.w > kWidth / 2 ? kMargin : b.frame ? kFrame : 1;
  for (uint8_t i = 0; i < b.n; ++i) {
    const Line& l    = b.line[i];
    Font        f    = l.font;
    const bool  high   = l.cy - cap_height(f) / 2 < kLockDown;  // beside the padlock
    const int16_t margin = b.lock && high ? kLockRoom : side;
    const int   room = b.w - 2 * margin;
    while (f != Font::Plain && c->textWidth(f, l.s) > room) {
      f = static_cast<Font>(static_cast<uint8_t>(f) - 1);
    }
    const int tw = c->textWidth(f, l.s);
    int       x  = margin;
    if (tw < room && l.align == Align::Center) x = (b.w - tw) / 2;
    if (tw < room && l.align == Align::Right) x = b.w - margin - tw;
    c->text(f, l.s, static_cast<int16_t>(x), static_cast<int16_t>(l.cy + cap_height(f) / 2));
  }
  if (b.frame) {
    constexpr int16_t t = kFrame;
    c->rect(0, 0, b.w, t, Ink::White);
    c->rect(0, static_cast<int16_t>(b.h - t), b.w, t, Ink::White);
    c->rect(0, 0, t, b.h, Ink::White);
    c->rect(static_cast<int16_t>(b.w - t), 0, t, b.h, Ink::White);
  }
  c->end();
}

}  // namespace

int16_t cap_height(Font f) {
  switch (f) {
    case Font::Large:  return 25;
    case Font::Medium: return 17;
    default:           return 13;
  }
}

uint8_t paint(const Screen& now, Screen* shown, bool* first, Canvas* c) {
  // Screens with the same layout can differ in how many rows they have: rows that went away
  // need clearing too.
  const bool all = *first || now.layout != shown->layout || now.n != shown->n;
  if (all) c->clearPanel();
  uint8_t drawn = 0;
  for (uint8_t i = 0; i < now.n; ++i) {
    if (!all && same(now.block[i], shown->block[i])) continue;
    draw_block(now.block[i], c);
    ++drawn;
  }
  *shown = now;
  *first = false;
  return drawn;
}

}  // namespace aqualink::ui

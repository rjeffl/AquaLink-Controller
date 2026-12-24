// SPDX-License-Identifier: MIT
//
// The panel's screens (FR-UI1 to FR-UI4, docs/img/panel-proposal.svg). Tasks FW-08 and FW-28.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). render() turns the latest state into colored
// blocks; ui/paint draws the ones that changed.
//
// The panel is 240 x 135 pixels in landscape. The bottom row says what each button does now.
// Every color comes with a word (FR-UI1).

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "ui/buttons.h"

namespace aqualink::ui {

inline constexpr int16_t kWidth  = 240;
inline constexpr int16_t kHeight = 135;

enum class Color : uint8_t { Black, White, Green, Amber, Red, Gray, Dark, Dim, Blue, Teal, Bar, Yellow };
uint32_t rgb(Color c);  // 0xRRGGBB

enum class Icon : uint8_t { None, Lamp, Valve, Pump };
enum class Font : uint8_t { Plain, Small, Medium, Large };  // drawn smaller if it doesn't fit
enum class Align : uint8_t { Left, Center, Right };

inline constexpr size_t kLineCap   = 32;
inline constexpr size_t kMaxLines  = 4;
inline constexpr size_t kMaxBlocks = 9;

struct Line {
  char    s[kLineCap];
  Font    font;
  Align   align;
  int16_t cy;  // the middle of the capitals, from the block's top
};

struct Block {
  int16_t x, y, w, h;
  Color   bg, fg;
  Icon    icon;
  int16_t icon_cy;
  bool    frame;  // the selected item
  bool    lock;   // a yellow padlock in the top right corner: the panel lock is on
  uint8_t n;
  Line    line[kMaxLines];
};
bool same(const Block& a, const Block& b);

enum class Layout : uint8_t { Overview, List, Control1, Control2, Control3, Confirm };

struct Screen {
  Layout  layout;  // a change clears the whole panel
  uint8_t n;
  Block   block[kMaxBlocks];
};

// The comms task's view of the network, for the device page.
struct NetView {
  bool    configured;  // Wi-Fi and broker set (config::net_configured)
  bool    wifi_up;
  int32_t rssi_dbm;    // INT32_MIN while Wi-Fi is down
  char    ip[16];
  bool    mqtt_up;
  char    device_id[config::kDeviceIdMax + 1];
  char    fw[48];
};

struct View {
  const controller::Snapshot* snap   = nullptr;  // nullptr until logic's first tick
  const alerts::AlertRecord*  recs   = nullptr;  // most severe first (contract §3.1)
  size_t                      n_recs = 0;
  size_t                      alert_count = 0;   // the true count, may exceed n_recs
  const NetView*              net    = nullptr;  // nullptr until comms's first pass
  Page                        page   = Page::Overview;
  Item                        selected = Item::System;
  Action                      armed  = Action::None;
  bool                        remind = false;    // "Open the ball valve"
  bool                        lock_hint = false;  // "Plumbing work? Lock first"
  const char*                 note   = nullptr;  // why logic refused the last action
  bool                        sim    = false;    // the stamplc_sim build
};

void render(const View& v, Screen* out);

// The overview's banner color, whatever screen is up. For the status light.
Color banner_color(const View& v);

}  // namespace aqualink::ui

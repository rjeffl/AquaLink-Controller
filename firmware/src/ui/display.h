// SPDX-License-Identifier: MIT
//
// Status pages on the panel (FR-UI1, FR-UI2). Task FW-08.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). render() turns the latest state into
// text rows; the ui task draws the rows that changed.
//
// The 1.14" panel in landscape, at the board layer's 12x16-pixel font, holds kRows rows of
// kCols characters. The last row is the prompt row: an armed action's prompt, or what
// each button does now. Pressures read
// "no sensor" while the `pressure` feature is off, and "--" while invalid.

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "ui/buttons.h"

namespace aqualink::ui {

inline constexpr size_t kRows = 8;
inline constexpr size_t kCols = 19;

struct Screen {
  char line[kRows][kCols + 1];
  bool alert[kRows];  // drawn white on red
};

// The comms task's view of the network, for the network page.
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
  const controller::Snapshot* snap;  // nullptr until logic's first tick
  const alerts::AlertRecord*  recs;  // most severe first (contract §3.1)
  size_t                      n_recs;
  size_t                      alert_count;  // the true count, may exceed n_recs
  const NetView*              net;          // nullptr until comms's first pass
  Action                      armed;
  bool                        sim;  // the stamplc_sim build
  config::Feature             feature = config::Feature::Pressure;  // the feature page's
  config::Spare               spare   = config::Spare::Relay2;       // the spare page's
};

const char* title(Page p);

void render(Page p, const View& v, Screen* out);

}  // namespace aqualink::ui

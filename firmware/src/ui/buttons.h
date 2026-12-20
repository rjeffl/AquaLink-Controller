// SPDX-License-Identifier: MIT
//
// The panel's behaviour: pages, the forced alert page, the buzzer, and the confirm guard
// for the protected actions (FR-UI1 to FR-UI4, FR-UV6 clear path). Task FW-08.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The ui task feeds it presses and the
// latest snapshot, sends the actions it returns to logic, and draws what display.h renders.
//
// Buttons:
//   A  next page, or cancel an armed action
//   B  panel shutdown, or enable while a shutdown holds (FR-UI4). Press twice.
//   C  clear latched safety faults (FR-UI3). Press twice. The only clear there is.
//
//      With no latch, on the warm-reset page: the next FR-A8 setting. On a feature page: that
//      feature's next setting (FR-C8). On a spare's page: enable or disable it (FR-A9, FR-DI4).
//      Press twice.
//
// Pages (FR-UI1): summary, pump and tank, alerts, network, warm reset, then one for each
// feature and one for each spare relay and input. "Home" is the alert page while
// the roll-up is `fault` and the summary otherwise.
//   - A fault that starts, or a new alert while one holds, jumps to the alert page (FR-UI2).
//   - With no press for kIdleReturnMs the panel goes home, so a person who pages away from
//     a fault and walks off leaves the fault on screen.
//
// Buzzer (FR-UI2): off unless the `buzzer` setting is on. A new alert while the roll-up is
// `fault` sounds the alarm now and every kAlarmRepeatMs until a button is pressed or the
// fault clears. A new alert at `attention` chirps once. A boot with a stored latch counts
// as new, so it sounds.

#pragma once

#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"
#include "ui/confirm.h"

namespace aqualink::ui {

enum class Page : uint8_t { Summary, Pump, Alerts, Network, Reset, Feature, Spare, Count };
inline constexpr uint8_t kPageCount = static_cast<uint8_t>(Page::Count);

enum class Beep : uint8_t { None, Chirp, Alarm };

inline constexpr uint32_t kIdleReturnMs  = 60000;
inline constexpr uint32_t kAlarmRepeatMs = 10000;

// What poll() needs from the logic snapshot and config.
struct PanelInputs {
  alerts::Rollup rollup;
  uint32_t       notify_seq;
  bool           buzzer_enabled;
};

class Panel {
 public:
  // One button press. Returns the action to send to logic now, or None.
  Action press(Button b, uint32_t now_ms, bool shutdown_held, bool any_latch);

  // Each ui pass, after the presses. Returns the beep to start now, if any.
  Beep poll(uint32_t now_ms, const PanelInputs& in);

  Page   page() const { return page_; }
  Action armed() const { return guard_.armed(); }
  config::Feature feature() const { return feature_; }  // what the feature page shows
  config::Spare   spare() const { return spare_; }      // and the spare page
  bool   alarming() const { return alarming_; }

 private:
  Page home() const { return fault_ ? Page::Alerts : Page::Summary; }

  ConfirmGuard guard_;
  Page         page_          = Page::Summary;
  config::Feature feature_    = config::Feature::Pressure;
  config::Spare   spare_      = config::Spare::Relay2;
  bool         fault_         = false;
  uint32_t     seen_seq_      = 0;
  uint32_t     last_press_ms_ = 0;
  bool         alarming_      = false;
  uint32_t     last_alarm_ms_ = 0;
};

}  // namespace aqualink::ui

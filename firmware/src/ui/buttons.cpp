// SPDX-License-Identifier: MIT
//
// Panel behaviour (FR-UI1 to FR-UI4). Task FW-08. Arduino-free.

#include "ui/buttons.h"

namespace aqualink::ui {

Action Panel::press(Button b, uint32_t now_ms, bool shutdown_held, bool any_latch) {
  alarming_      = false;  // any press silences the alarm until the next alert
  last_press_ms_ = now_ms;
  guard_.poll(now_ms);
  const bool   was_armed = guard_.armed() != Action::None;
  const Action page_c    = page_ == Page::Reset     ? Action::NextReset
                           : page_ == Page::Feature ? Action::NextFeature
                           : page_ == Page::Spare   ? Action::NextSpare
                                                    : Action::None;
  const Action a         = guard_.press(b, now_ms, shutdown_held, any_latch, page_c);
  // A pages only when it isn't cancelling an armed action.
  if (b == Button::A && !was_armed) {
    const size_t next  = static_cast<size_t>(feature_) + 1;
    const size_t nexts = static_cast<size_t>(spare_) + 1;
    if (page_ == Page::Feature && next < config::kFeatureCount) {
      feature_ = static_cast<config::Feature>(next);
    } else if (page_ == Page::Spare && nexts < config::kSpareCount) {
      spare_ = static_cast<config::Spare>(nexts);
    } else {
      page_    = static_cast<Page>((static_cast<uint8_t>(page_) + 1) % kPageCount);
      feature_ = config::Feature::Pressure;
      spare_   = config::Spare::Relay2;
    }
  }
  return a;
}

Beep Panel::poll(uint32_t now_ms, const PanelInputs& in) {
  guard_.poll(now_ms);
  const bool fault     = in.rollup == alerts::Rollup::Fault;
  const bool new_alert = in.notify_seq != seen_seq_;
  seen_seq_            = in.notify_seq;

  // FR-UI2: a fault that starts, or a new alert while one holds, takes the screen.
  // A setting armed on the page it replaces is dropped: C there must mean clear.
  if (fault && (!fault_ || new_alert)) {
    page_ = Page::Alerts;
    if (guard_.armed() == Action::NextReset || guard_.armed() == Action::NextFeature ||
        guard_.armed() == Action::NextSpare) {
      guard_.cancel();
    }
  }
  fault_ = fault;
  if (now_ms - last_press_ms_ >= kIdleReturnMs && guard_.armed() == Action::None) {
    page_ = home();
  }

  Beep beep = Beep::None;
  if (!fault) alarming_ = false;
  if (new_alert) {
    if (fault) {
      alarming_      = true;
      last_alarm_ms_ = now_ms;
      beep           = Beep::Alarm;
    } else if (in.rollup == alerts::Rollup::Attention) {
      beep = Beep::Chirp;
    }
  } else if (alarming_ && now_ms - last_alarm_ms_ >= kAlarmRepeatMs) {
    last_alarm_ms_ = now_ms;
    beep           = Beep::Alarm;
  }
  if (!in.buzzer_enabled) {
    alarming_ = false;
    beep      = Beep::None;
  }
  return beep;
}

}  // namespace aqualink::ui

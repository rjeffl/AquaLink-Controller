// SPDX-License-Identifier: MIT
//
// Confirm guard (FR-UI3, FR-UI4). Task FW-06. Arduino-free.

#include "ui/confirm.h"

namespace aqualink::ui {

const char* prompt(Action a) {
  switch (a) {
    case Action::ClearLatches: return "C again: clear";
    case Action::Shutdown:     return "B again: shut down";
    case Action::Enable:       return "B again: enable";
    case Action::NextReset:
    case Action::NextFeature:
    case Action::NextSpare:    return "C again: change";
    case Action::None:         return "";
  }
  return "";
}

void ConfirmGuard::poll(uint32_t now_ms) {
  if (armed_ != Action::None && now_ms - armed_at_ >= kConfirmWindowMs) armed_ = Action::None;
}

Action ConfirmGuard::press(Button b, uint32_t now_ms, bool shutdown_held, bool any_latch,
                           Action page_c) {
  poll(now_ms);
  if (armed_ != Action::None) {
    const Action a = armed_;
    armed_         = Action::None;
    return b == button_ ? a : Action::None;  // the same button confirms; any other cancels
  }
  Action want = Action::None;
  if (b == Button::C && any_latch) want = Action::ClearLatches;
  if (b == Button::C && !any_latch) want = page_c;
  if (b == Button::B) want = shutdown_held ? Action::Enable : Action::Shutdown;
  if (want != Action::None) {
    armed_    = want;
    button_   = b;
    armed_at_ = now_ms;
  }
  return Action::None;
}

}  // namespace aqualink::ui

// SPDX-License-Identifier: MIT
//
// Confirm guard for the panel's protected actions (FR-UI3, FR-UI4). Task FW-06; FW-08
// builds the full UI around it.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// An action takes two presses of its button within kConfirmWindowMs: the first arms it and
// the display asks for confirmation, the second performs it. Any other button, or the
// window running out, cancels. Buttons:
//   A  cancel (otherwise, in ui/buttons, the next page)
//   B  panel shutdown, or enable while a shutdown holds (FR-UI4)
//   C  clear latched safety faults (FR-UI3), the only clear there is. With no latch, on the
//      warm-reset page, the next choice of the FR-A8 settings

#pragma once

#include <cstdint>

namespace aqualink::ui {

inline constexpr uint32_t kConfirmWindowMs = 5000;

enum class Button : uint8_t { A, B, C };
enum class Action : uint8_t { None, ClearLatches, Shutdown, Enable, NextReset };

const char* prompt(Action a);  // "C again: clear", ...; fits one panel row

class ConfirmGuard {
 public:
  // A press. Returns the action to perform now, or None (armed, cancelled or ignored).
  // `shutdown_held` picks what B arms; `any_latch` whether C arms the clear, which comes
  // before anything else C does. `reset_page`: the warm-reset page is showing.
  Action press(Button b, uint32_t now_ms, bool shutdown_held, bool any_latch,
               bool reset_page = false);
  // Expires an armed action. Call each ui pass.
  void   poll(uint32_t now_ms);

  Action armed() const { return armed_; }

 private:
  Action   armed_    = Action::None;
  Button   button_   = Button::A;
  uint32_t armed_at_ = 0;
};

}  // namespace aqualink::ui

// SPDX-License-Identifier: MIT
//
// The panel's behaviour: pages, the control screen, the confirm guard for the protected
// actions, the return to the overview, and the buzzer (FR-UI1 to FR-UI4, FR-UV6 clear path).
// Tasks FW-08 and FW-28.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The ui task feeds it presses and the
// latest snapshot, sends the actions it returns to logic, and draws what ui/display renders.
//
// Buttons:
//               overview, info pages      control                 confirm
//   A           next page                 back to the overview    cancel
//   B           open control              next item, if several   cancel
//   C           clear, if there's         change the item         yes
//               something to clear
//
// - **An action takes two presses:** one opens the confirm screen, which names it, and C there
//   performs it. Anything else, or kConfirmWindowMs without a press, cancels.
// - **An action says what to do, never "the other one".** A command from HA between the two
//   presses can't turn an off into an on.
// - **A new fault, or a new alert during one, brings back the overview** (FR-UI2) and drops the
//   control or confirm screen. So does a new safety latch. C then means clear.
// - **What a clear covers is what its screen named.** A new alert drops an open clear screen, and
//   logic refuses a clear whose shownSeq() is out of date.
// - **Control opens under a latch too,** if someone asks for it: UV must be possible to turn off
//   then. Turning things on is the interlock's to refuse.
//
// Buzzer (FR-UI2): off unless the `buzzer` setting is on. A new alert while the roll-up is
// `fault` sounds the alarm now and every kAlarmRepeatMs until a button is pressed or the
// fault clears. A new alert at `attention` chirps once. A boot with a stored latch counts
// as new, so it sounds.

#pragma once

#include <cstddef>
#include <cstdint>

#include "logic/controller.h"

namespace aqualink::ui {

enum class Button : uint8_t { A, B, C };

// The first kInfoPages are the ones A steps through.
enum class Page : uint8_t { Overview, Alerts, Sensors, Temperature, Device, Control };
inline constexpr uint8_t kInfoPages = 5;

enum class Action : uint8_t {
  None, Clear, SystemOn, SystemOff, UvOn, UvOff, ValveOpen, ValveClose,
  OffNow,  // everything off at once, with no wait and no interlock test
  Lock, Unlock,  // FR-A10: HA and the console can't turn anything on
};
const char* name(Action a);  // for the log and the event ring: "system off"

// What the control screen offers (FR-UI4), in order:
// - OffNow, first, while a UV-off counts down or is being tested.
// - `auto`: the water system. Also the valve, if UV is on and the valve was closed on its own,
//   because the system control could reopen it only by turning UV off first.
// - `manual`: UV and the valve.
// - Lock, always last: the panel lock (FR-A10), whatever UV and the valve are doing.
enum class Item : uint8_t { OffNow, System, Uv, Valve, Lock };
inline constexpr size_t kMaxItems = 4;
struct Items {
  uint8_t n = 0;
  Item    item[kMaxItems] = {};
};
Items  control_items(const controller::Snapshot& s);
Action item_action(Item i, const controller::Snapshot& s);  // what C asks for
bool   off_countdown(const controller::Snapshot& s);

enum class Beep : uint8_t { None, Chirp, Alarm };

inline constexpr uint32_t kConfirmWindowMs = 5000;
inline constexpr uint32_t kIdleReturnMs    = 60000;
inline constexpr uint32_t kAlarmRepeatMs   = 10000;
inline constexpr uint32_t kRemindMs        = 300000;  // "Open the ball valve", or until flow
inline constexpr uint32_t kNoteMs          = 6000;

class Panel {
 public:
  // One button press. Returns the action to send to logic now, or None. `s`: nullptr before
  // logic's first tick, when only A does anything.
  Action press(Button b, uint32_t now_ms, const controller::Snapshot* s);

  // Each ui pass, after the presses. Returns the beep to start now, if any.
  Beep poll(uint32_t now_ms, const controller::Snapshot* s);

  // Logic refused an action. The overview says why for kNoteMs, or until a press.
  void refused(const char* reason, uint32_t now_ms);

  Page        page() const { return page_; }
  Item        selected() const { return selected_; }
  Action      armed() const { return armed_; }  // not None: the confirm screen is up
  bool        remind() const { return remind_; }
  // "Plumbing work? Lock first": after an off or a valve close here, until it's locked or
  // kRemindMs after the countdown.
  bool        lockHint() const { return lock_hint_; }
  const char* note() const { return note_; }     // nullptr for none
  uint32_t    shownSeq() const { return seen_seq_; }  // the alerts on screen: goes with a Clear
  bool        alarming() const { return alarming_; }

 private:
  void toOverview() {
    page_  = Page::Overview;
    armed_ = Action::None;
  }
  void expire(uint32_t now_ms);

  Page        page_          = Page::Overview;
  Item        selected_      = Item::System;
  Action      armed_         = Action::None;
  uint32_t    armed_at_      = 0;
  bool        fault_         = false;
  bool        latch_         = false;
  uint32_t    seen_seq_      = 0;
  uint32_t    last_press_ms_ = 0;
  bool        alarming_      = false;
  uint32_t    last_alarm_ms_ = 0;
  bool        off_seen_      = false;  // UV or the system was turned off, and hasn't reopened since
  bool        remind_        = false;
  uint32_t    remind_since_  = 0;
  uint32_t    remind_seq_    = 0;      // Droplet's last interval when the valve opened
  bool        lock_hint_     = false;
  uint32_t    lock_hint_since_ = 0;
  const char* note_          = nullptr;
  uint32_t    note_at_       = 0;
};

// What logic does with a confirmed press: the only caller of the controller's clear and of its
// panel lock and Source::Panel commands. `shown_seq` is Panel::shownSeq() from the press.
interlock::CmdResult perform(Action a, uint32_t shown_seq, controller::Controller* ctl,
                             clock::Now now);

// Plain words for a refusal's reason code (contract §4.7). Static storage.
const char* refusal_text(const char* reason);

}  // namespace aqualink::ui

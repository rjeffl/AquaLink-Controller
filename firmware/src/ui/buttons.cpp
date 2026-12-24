// SPDX-License-Identifier: MIT
//
// Panel behaviour (FR-UI1 to FR-UI4). Tasks FW-08 and FW-28. Arduino-free.

#include "ui/buttons.h"

#include <cstring>

namespace aqualink::ui {

namespace {

using interlock::ValveMode;

bool is_auto(const controller::Snapshot& s) {
  return s.control_mode == config::ControlMode::Auto;
}

// The valve is open or due to open by itself. A close that's still waiting counts as shut.
bool valve_wanted(const controller::Snapshot& s) {
  return !s.valve.pending_close &&
         (s.valve.relay || s.valve.mode != ValveMode::Closed);
}

bool has(const Items& items, Item want) {
  for (uint8_t i = 0; i < items.n; ++i) {
    if (items.item[i] == want) return true;
  }
  return false;
}

// Droplet shows flow in an interval that began after its interval `seq` ended: the one in progress then
// can hold flow from before. Only at `on`, because `observe` acts on nothing (FR-C8). The flow
// is a number only while Droplet is fresh.
bool flow_since(const controller::Snapshot& s, uint32_t seq) {
  const droplet::View& d = s.droplet;
  return s.features[static_cast<size_t>(config::Feature::Droplet)] == config::FeatureMode::On &&
         d.fresh == 1 && d.flow_gpm > 0 && static_cast<int32_t>(d.interval.seq - seq) >= 2;
}

}  // namespace

const char* name(Action a) {
  switch (a) {
    case Action::Clear:      return "clear";
    case Action::SystemOn:   return "system on";
    case Action::SystemOff:  return "system off";
    case Action::UvOn:       return "uv on";
    case Action::UvOff:      return "uv off";
    case Action::ValveOpen:  return "valve open";
    case Action::ValveClose: return "valve close";
    case Action::OffNow:     return "off now";
    case Action::Lock:       return "lock";
    case Action::Unlock:     return "unlock";
    case Action::None:       return "";
  }
  return "";
}

bool off_countdown(const controller::Snapshot& s) {
  return s.uv.pending == interlock::Pending::Off || s.system.phase == interlock::Phase::Testing;
}

Items control_items(const controller::Snapshot& s) {
  Items out;
  auto  add = [&out](Item i) { out.item[out.n++] = i; };
  if (off_countdown(s)) add(Item::OffNow);
  if (is_auto(s)) {
    add(Item::System);
    if (s.system.on && !valve_wanted(s)) add(Item::Valve);
  } else {
    add(Item::Uv);
    add(Item::Valve);
  }
  add(Item::Lock);
  return out;
}

Action item_action(Item i, const controller::Snapshot& s) {
  switch (i) {
    case Item::OffNow: return Action::OffNow;
    case Item::System: return s.system.on ? Action::SystemOff : Action::SystemOn;
    case Item::Uv:     return s.system.on ? Action::UvOff : Action::UvOn;
    case Item::Valve:  return valve_wanted(s) ? Action::ValveClose : Action::ValveOpen;
    case Item::Lock:   return s.system.locked ? Action::Unlock : Action::Lock;
  }
  return Action::None;
}

void Panel::expire(uint32_t now_ms) {
  if (armed_ != Action::None && now_ms - armed_at_ >= kConfirmWindowMs) armed_ = Action::None;
  if (note_ != nullptr && now_ms - note_at_ >= kNoteMs) note_ = nullptr;
  if (remind_ && now_ms - remind_since_ >= kRemindMs) remind_ = false;
  if (lock_hint_ && now_ms - lock_hint_since_ >= kRemindMs) lock_hint_ = false;
}

Action Panel::press(Button b, uint32_t now_ms, const controller::Snapshot* s) {
  expire(now_ms);
  alarming_      = false;  // any press silences the alarm until the next alert
  last_press_ms_ = now_ms;
  note_          = nullptr;

  if (armed_ != Action::None) {
    const Action a = armed_;
    armed_         = Action::None;
    if (b != Button::C) return Action::None;
    page_ = Page::Overview;  // it shows the wait
    switch (a) {
      case Action::SystemOff:
      case Action::UvOff:
      case Action::ValveClose:
      case Action::OffNow:
        lock_hint_       = true;
        lock_hint_since_ = now_ms;
        break;
      case Action::SystemOn:
      case Action::UvOn:
      case Action::ValveOpen:
        lock_hint_ = false;
        break;
      default: break;
    }
    return a;
  }

  if (b == Button::A) {
    page_ = page_ == Page::Control
                ? Page::Overview
                : static_cast<Page>((static_cast<uint8_t>(page_) + 1) % kInfoPages);
    return Action::None;
  }
  if (s == nullptr) return Action::None;

  Action ask = Action::None;
  if (page_ == Page::Control) {
    const Items items = control_items(*s);
    uint8_t     at    = 0;
    while (at < items.n && items.item[at] != selected_) ++at;
    if (at == items.n) {
      // The item on screen has just gone. Show what's selected now before acting on it.
      selected_ = items.item[0];
    } else if (b == Button::B) {
      selected_ = items.item[(at + 1) % items.n];
    } else {
      ask = item_action(selected_, *s);
    }
  } else if (b == Button::B) {
    page_     = Page::Control;
    selected_ = control_items(*s).item[0];
  } else if (s->to_clear > 0) {
    ask = Action::Clear;
  }
  if (ask != Action::None) {
    armed_    = ask;
    armed_at_ = now_ms;
  }
  return Action::None;
}

void Panel::refused(const char* reason, uint32_t now_ms) {
  note_    = refusal_text(reason);
  note_at_ = now_ms;
}

Beep Panel::poll(uint32_t now_ms, const controller::Snapshot* s) {
  expire(now_ms);
  if (s == nullptr) return Beep::None;
  const bool fault     = s->rollup == alerts::Rollup::Fault;
  const bool new_alert = s->notify_seq != seen_seq_;
  const bool new_latch = s->any_latch && !latch_;
  seen_seq_            = s->notify_seq;
  latch_               = s->any_latch;

  // FR-UI2: a fault that starts, or a new alert while one holds, takes the screen.
  if (new_latch || (fault && (!fault_ || new_alert))) toOverview();
  if (new_alert && armed_ == Action::Clear) armed_ = Action::None;  // it didn't name this one
  fault_ = fault;
  if (now_ms - last_press_ms_ >= kIdleReturnMs && armed_ == Action::None) page_ = Page::Overview;
  if (page_ == Page::Control) {
    const Items items = control_items(*s);
    if (!has(items, selected_)) selected_ = items.item[0];
  }

  // FR-UI4: the ball valve reminder, from the first opening after an off.
  if (s->started && !s->system.on) {
    off_seen_ = true;
    remind_   = false;
  } else if (off_seen_ && s->valve.state == interlock::ValveState::Open) {
    off_seen_     = false;
    remind_       = true;
    remind_since_ = now_ms;
    remind_seq_   = s->droplet.interval.seq;
  }
  if (remind_ && flow_since(*s, remind_seq_)) remind_ = false;

  // FR-A10. The countdown can outlast the hint's own time.
  if (s->system.locked) lock_hint_ = false;
  if (lock_hint_ && off_countdown(*s)) lock_hint_since_ = now_ms;

  Beep beep = Beep::None;
  if (!fault) alarming_ = false;
  if (new_alert) {
    if (fault) {
      alarming_      = true;
      last_alarm_ms_ = now_ms;
      beep           = Beep::Alarm;
    } else if (s->rollup == alerts::Rollup::Attention) {
      beep = Beep::Chirp;
    }
  } else if (alarming_ && now_ms - last_alarm_ms_ >= kAlarmRepeatMs) {
    last_alarm_ms_ = now_ms;
    beep           = Beep::Alarm;
  }
  if (!s->buzzer) {
    alarming_ = false;
    beep      = Beep::None;
  }
  return beep;
}

interlock::CmdResult perform(Action a, uint32_t shown_seq, controller::Controller* ctl,
                             clock::Now now) {
  using interlock::Result;
  using interlock::SystemCmd;
  using interlock::UvCmd;
  using interlock::ValveCmd;
  constexpr auto kPanel = interlock::Source::Panel;
  switch (a) {
    case Action::Clear:
      if (!ctl->panelClearShown(shown_seq, now)) return {Result::Rejected, "new_alert"};
      return {Result::Accepted, ""};
    case Action::SystemOn:   return ctl->systemCommand(SystemCmd::On, now, kPanel);
    case Action::SystemOff:  return ctl->systemCommand(SystemCmd::Off, now, kPanel);
    case Action::UvOn:       return ctl->uvCommand(UvCmd::On, now, kPanel);
    case Action::UvOff:      return ctl->uvCommand(UvCmd::Off, now, kPanel);
    case Action::ValveOpen:  return ctl->valveCommand(ValveCmd::OpenRequest, now, kPanel);
    case Action::ValveClose: return ctl->valveCommand(ValveCmd::Closed, now, kPanel);
    case Action::OffNow:
      ctl->panelShutdown(now);
      return {Result::Accepted, ""};
    case Action::Lock:   return ctl->panelLock(true);
    case Action::Unlock: return ctl->panelLock(false);
    case Action::None: break;
  }
  return {Result::Ignored, ""};
}

const char* refusal_text(const char* reason) {
  static constexpr struct {
    const char* reason;
    const char* text;
  } kText[] = {
      {"interlock: uv_not_ready", "UV isn't ready"},
      {"interlock: uv_fault", "Clear the fault first"},
      {"interlock: valve_fault", "Clear the fault first"},
      {"interlock: interlock_fault", "Clear the fault first"},
      {"interlock: branch_lost", "No power to the valve"},
      {"interlock: mains_loss", "Mains power is out"},
      {"new_alert", "New alert: look first"},
  };
  for (const auto& t : kText) {
    if (std::strcmp(t.reason, reason) == 0) return t.text;
  }
  return "Not possible now";
}

}  // namespace aqualink::ui

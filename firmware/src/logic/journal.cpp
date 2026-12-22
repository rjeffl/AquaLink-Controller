// SPDX-License-Identifier: MIT
//
// Events from the logic task. Task FW-11. Arduino-free.

#include "logic/journal.h"

namespace aqualink::journal {

using storage::EventKind;
using storage::make_event;

namespace {

const char* or_none(const char* s) { return s[0] != '\0' ? s : "none"; }

}  // namespace

void Journal::onAlert(alerts::AlertChange change, const alerts::AlertRecord& rec,
                      alerts::Now now) {
  const char*    id = alerts::info(rec.id).wire_id;
  storage::Event e;
  switch (change) {
    case alerts::AlertChange::Raised:
    case alerts::AlertChange::Rose:
      e = make_event(EventKind::AlertRaise, now, "%s %s: %s", id, alerts::wire(rec.severity),
                     rec.reason);
      break;
    case alerts::AlertChange::Resolved: e = make_event(EventKind::AlertResolve, now, "%s", id); break;
    case alerts::AlertChange::Acked:    e = make_event(EventKind::AlertAck, now, "%s", id);     break;
    case alerts::AlertChange::Cleared:  e = make_event(EventKind::AlertClear, now, "%s", id);   break;
  }
  e.alert = static_cast<uint8_t>(rec.id);
  sink_(e);
}

void Journal::observe(const controller::Snapshot& s) {
  const clock::Now now{s.mono_s, s.unix_s};
  if (have_) {
    if (s.uv.mode != last_.uv.mode || s.uv.state != last_.uv.state ||
        s.uv.power != last_.uv.power) {
      sink_(make_event(EventKind::Uv, now, "state=%s mode=%s power=%d off_reason=%s",
                       interlock::wire(s.uv.state), interlock::wire(s.uv.mode), s.uv.power,
                       or_none(interlock::wire(s.uv.off_reason))));
    }
    if (s.valve.mode != last_.valve.mode || s.valve.state != last_.valve.state ||
        s.valve.relay != last_.valve.relay) {
      sink_(make_event(EventKind::Valve, now, "state=%s mode=%s relay=%d closed=%s",
                       interlock::wire(s.valve.state), interlock::wire(s.valve.mode),
                       s.valve.relay, or_none(interlock::wire(s.valve.closed_reason))));
    }
    const interlock::TestRecord &t = s.system.test, &was = last_.system.test;
    if (t.result != interlock::TestResult::None &&
        (t.result != was.result || t.unix_s != was.unix_s || t.drop_ms != was.drop_ms)) {
      sink_(make_event(EventKind::Valve, now, "interlock_test=%s drop_ms=%u",
                       interlock::wire(t.result), static_cast<unsigned>(t.drop_ms)));
    }
    if (s.system.hold != last_.system.hold) {
      sink_(make_event(EventKind::Setting, now, "panel_hold=%s",
                       or_none(interlock::wire(s.system.hold))));
    }
    if (s.control_mode != last_.control_mode) {
      sink_(make_event(EventKind::Setting, now, "control_mode=%s", config::wire(s.control_mode)));
    }
  }
  last_ = s;
  have_ = true;
}

}  // namespace aqualink::journal

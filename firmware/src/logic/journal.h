// SPDX-License-Identifier: MIT
//
// Turns what happens in the logic task into events for the flash ring (FR-A2). Task FW-11.
//
// ARDUINO-FREE: builds under env:native.
//
// It only watches: alerts through the registry's observer, UV and valve through successive
// snapshots. Nothing here feeds back into the interlock. The sink must not block.

#pragma once

#include "logic/alerts.h"
#include "logic/controller.h"
#include "storage/events.h"

namespace aqualink::journal {

using EventSink = void (*)(const storage::Event& e);

class Journal : public alerts::AlertObserver {
 public:
  explicit Journal(EventSink sink) : sink_(sink) {}

  void onAlert(alerts::AlertChange change, const alerts::AlertRecord& rec,
               alerts::Now now) override;

  // Once per logic tick, after it. The first call sets the baseline: both relays are off at
  // boot, and the Boot event says so.
  void observe(const controller::Snapshot& s);

 private:
  EventSink            sink_;
  bool                 have_ = false;
  controller::Snapshot last_{};
};

}  // namespace aqualink::journal

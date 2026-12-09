// SPDX-License-Identifier: MIT
//
// Trial boot (FR-C5). Task FW-19. Arduino-free.

#include "service/trial_boot.h"

namespace aqualink::trial {

Verdict decide(bool pending, bool broker_seen, uint32_t uptime_ms) {
  if (!pending) return Verdict::None;
  if (broker_seen) return Verdict::MarkGood;
  if (uptime_ms >= kTrialTimeoutMs) return Verdict::RollBack;
  return Verdict::Wait;
}

const char* wire(Verdict v) {
  switch (v) {
    case Verdict::None:     return "none";
    case Verdict::Wait:     return "trial";
    case Verdict::MarkGood: return "mark_good";
    case Verdict::RollBack: return "roll_back";
  }
  return "";
}

}  // namespace aqualink::trial

// SPDX-License-Identifier: MIT
//
// Mains and UPS slot (FW-33). FW-15 builds it. Arduino-free.

#include "sensors/power.h"

#include <cstdio>

namespace aqualink::power {

const char* wire(RideEnd e) {
  switch (e) {
    case RideEnd::Restored: return "restored";
    case RideEnd::Shutdown: return "shutdown";
    case RideEnd::None:     break;
  }
  return "";
}

void Monitor::begin(clock::Now) {}
void Monitor::tick(const Inputs&, clock::Now) {}
void Monitor::stop(clock::Now) { view_ = View{}; }
bool Monitor::forget(clock::Now) { return true; }
bool Monitor::flush(clock::Now) { return true; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "mains: nothing measured yet");
  return true;
}

}  // namespace aqualink::power

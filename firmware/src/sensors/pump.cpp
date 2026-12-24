// SPDX-License-Identifier: MIT
//
// Pump slot (FW-33). FW-14 builds it. Arduino-free.

#include "sensors/pump.h"

#include <cstdio>

namespace aqualink::pump {

const char* wire(Source s) { return s == Source::Ct ? "ct" : "di4"; }

void Monitor::begin(clock::Now) {}
void Monitor::sample(const analog::Frame&) {}
void Monitor::tick(const Inputs&, clock::Now) {}
void Monitor::stop(clock::Now) { view_ = View{}; }
bool Monitor::forget(clock::Now) { return true; }
bool Monitor::flush(clock::Now) { return true; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "pump: nothing measured yet");
  return true;
}

}  // namespace aqualink::pump

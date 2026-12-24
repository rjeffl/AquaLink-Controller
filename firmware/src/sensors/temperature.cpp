// SPDX-License-Identifier: MIT
//
// Temperature slot (FW-33). FW-24 builds it. Arduino-free.

#include "sensors/temperature.h"

#include <cstdio>

namespace aqualink::temperature {

const char* wire(Probe p) {
  switch (p) {
    case Probe::Tank:      return "tank";
    case Probe::UvChamber: return "uv_chamber";
    case Probe::PipeAir:   return "pipe_air";
    case Probe::Count:     break;
  }
  return "";
}

const char* wire(Fault f) {
  switch (f) {
    case Fault::Open:   return "open";
    case Fault::Short:  return "short";
    case Fault::Rail:   return "rail";
    case Fault::Modbus: return "modbus";
    case Fault::None:   break;
  }
  return "";
}

void Monitor::sample(const analog::Frame&) {}
void Monitor::tick(uint32_t, clock::Now) {}
void Monitor::stop(clock::Now) { view_ = View{}; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "temperature: nothing measured yet");
  return true;
}

}  // namespace aqualink::temperature

// SPDX-License-Identifier: MIT
//
// Capture slot (FW-33). FW-17 builds it. Arduino-free.

#include "storage/capture.h"

#include <cstdio>

namespace aqualink::capture {

void Recorder::sample(const analog::Frame&) {}
void Recorder::tick(uint32_t, clock::Now) {}
void Recorder::stop(clock::Now) { view_ = View{}; }
bool Recorder::forget(clock::Now) { return true; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "capture: not built yet");
  return true;
}

}  // namespace aqualink::capture

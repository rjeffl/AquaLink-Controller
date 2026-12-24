// SPDX-License-Identifier: MIT
//
// Leak detection slot (FW-33). FW-16 builds it. Arduino-free.

#include "logic/leaks.h"

#include <cstdio>

namespace aqualink::leaks {

void Monitor::begin(clock::Now) {}
void Monitor::tick(const Inputs&, clock::Now) {}
void Monitor::stop(clock::Now) { view_ = View{}; }
bool Monitor::forget(clock::Now) { return true; }
bool Monitor::flush(clock::Now) { return true; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "leaks: nothing measured yet");
  return true;
}

}  // namespace aqualink::leaks

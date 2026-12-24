// SPDX-License-Identifier: MIT
//
// Droplet slot (FW-33). FW-13 builds it. Arduino-free.

#include "comms/droplet.h"

#include <cstdio>

namespace aqualink::droplet {

void Monitor::tick(const Inputs&, clock::Now) {}

void Monitor::stop(clock::Now) { view_ = View{}; }

bool show(const View&, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  std::snprintf(out, cap, "droplet: nothing measured yet");
  return true;
}

}  // namespace aqualink::droplet

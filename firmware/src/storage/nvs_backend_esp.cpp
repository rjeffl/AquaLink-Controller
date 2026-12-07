// SPDX-License-Identifier: MIT
//
// NVS backend through Arduino Preferences. Task FW-02. Device only.

#include "storage/nvs_backend_esp.h"

#include <Preferences.h>

namespace aqualink::storage {
namespace {
Preferences g_prefs;
constexpr const char* kNamespace = "aqualink";
}  // namespace

bool EspNvsBackend::begin() {
  open_ = g_prefs.begin(kNamespace, /*readOnly=*/false);
  return open_;
}

bool EspNvsBackend::read(const char* key, uint8_t* buf, size_t cap, size_t* len) {
  *len = 0;
  if (!open_) return false;
  size_t n = g_prefs.getBytesLength(key);
  *len     = n;
  if (n == 0 || n > cap) return false;
  return g_prefs.getBytes(key, buf, cap) == n;
}

bool EspNvsBackend::write(const char* key, const uint8_t* data, size_t len) {
  return open_ && g_prefs.putBytes(key, data, len) == len;
}

bool EspNvsBackend::erase(const char* key) { return open_ && g_prefs.remove(key); }

}  // namespace aqualink::storage

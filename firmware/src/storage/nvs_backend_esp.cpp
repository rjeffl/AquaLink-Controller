// SPDX-License-Identifier: MIT
//
// NVS backend. Tasks FW-02, FW-32. Device only.

#include "storage/nvs_backend_esp.h"

#include "log/log.h"

namespace aqualink::storage {
namespace {
constexpr const char* kTag       = "nvs";
constexpr const char* kNamespace = "aqualink";
}  // namespace

// The Arduino core has initialised the partition by now.
bool EspNvsBackend::begin() {
  if (open_) return true;
  const esp_err_t e = nvs_open(kNamespace, NVS_READWRITE, &handle_);
  open_             = e == ESP_OK;
  if (!open_) LOG_E(kTag, "open failed: %s", esp_err_to_name(e));
  return open_;
}

bool EspNvsBackend::read(const char* key, uint8_t* buf, size_t cap, size_t* len) {
  *len = kReadError;
  if (!open_) return false;
  size_t    n = 0;
  esp_err_t e = nvs_get_blob(handle_, key, nullptr, &n);
  if (e == ESP_ERR_NVS_NOT_FOUND) {
    *len = 0;
    return false;
  }
  if (e == ESP_OK && n > cap) {
    *len = n;
    return false;
  }
  if (e == ESP_OK && n != 0) {
    size_t got = cap;
    e          = nvs_get_blob(handle_, key, buf, &got);
    if (e == ESP_OK && got == n) {
      *len = n;
      return true;
    }
  }
  // An empty record counts too: the firmware never writes one.
  LOG_E(kTag, "read failed key=%s: %s", key, esp_err_to_name(e));
  return false;
}

bool EspNvsBackend::write(const char* key, const uint8_t* data, size_t len) {
  if (!open_) return false;
  esp_err_t e = nvs_set_blob(handle_, key, data, len);
  if (e == ESP_OK) e = nvs_commit(handle_);
  if (e != ESP_OK) LOG_E(kTag, "write failed key=%s: %s", key, esp_err_to_name(e));
  return e == ESP_OK;
}

bool EspNvsBackend::erase(const char* key) {
  return open_ && nvs_erase_key(handle_, key) == ESP_OK && nvs_commit(handle_) == ESP_OK;
}

}  // namespace aqualink::storage

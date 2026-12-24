// SPDX-License-Identifier: MIT
//
// storage::Backend on the ESP32's NVS partition. Tasks FW-02, FW-32.
//
// DEVICE ONLY: not in env:native. Each write is committed before it returns. It uses ESP-IDF's NVS
// calls, not Arduino Preferences, which reports a record of length 0 for every read error: a latch
// that couldn't be read looked like no latch. The records are the same.

#pragma once

#include <nvs.h>

#include "storage/nvs_store.h"

namespace aqualink::storage {

class EspNvsBackend : public Backend {
 public:
  // Opens the "aqualink" namespace. False if NVS can't be opened: reads then give kReadError
  // and writes fail, so config runs on defaults and every latch is set.
  bool begin();

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override;
  bool write(const char* key, const uint8_t* data, size_t len) override;
  bool erase(const char* key) override;

 private:
  nvs_handle_t handle_ = 0;
  bool         open_   = false;
};

}  // namespace aqualink::storage

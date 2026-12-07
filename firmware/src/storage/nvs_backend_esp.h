// SPDX-License-Identifier: MIT
//
// storage::Backend on the ESP32's NVS partition, through Arduino Preferences. Task FW-02.
//
// DEVICE ONLY: not in env:native. Each write is committed by Preferences before it returns.

#pragma once

#include "storage/nvs_store.h"

namespace aqualink::storage {

class EspNvsBackend : public Backend {
 public:
  // Opens the "aqualink" namespace. False if NVS can't be opened; reads then find nothing
  // and writes fail, so config runs on defaults and latches live in RAM only.
  bool begin();

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override;
  bool write(const char* key, const uint8_t* data, size_t len) override;
  bool erase(const char* key) override;

 private:
  bool open_ = false;
};

}  // namespace aqualink::storage

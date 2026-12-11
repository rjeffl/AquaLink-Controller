// SPDX-License-Identifier: MIT
//
// The `storage` partition as a FlashRegion (D29). Task FW-11. Device only.
//
// An erase or write stops code running from flash on both cores until it's done, as an NVS
// commit does: about 45 ms for a sector erase, once per 4 KB written.

#pragma once

#include <esp_partition.h>

#include "storage/flash_ring.h"

namespace aqualink::storage {

class EspFlashRegion : public FlashRegion {
 public:
  bool begin() {
    part_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    return part_ != nullptr;
  }
  uint32_t size() const override { return part_ != nullptr ? part_->size : 0; }
  bool     read(uint32_t off, void* out, size_t len) override {
    return part_ != nullptr && esp_partition_read(part_, off, out, len) == ESP_OK;
  }
  bool write(uint32_t off, const void* data, size_t len) override {
    return part_ != nullptr && esp_partition_write(part_, off, data, len) == ESP_OK;
  }
  bool erase(uint32_t off) override {
    return part_ != nullptr && esp_partition_erase_range(part_, off, kSectorBytes) == ESP_OK;
  }

 private:
  const esp_partition_t* part_ = nullptr;
};

}  // namespace aqualink::storage

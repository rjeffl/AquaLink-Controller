// SPDX-License-Identifier: MIT
//
// Hardware watchdog (FR-A4). Task FW-05.

#include "board/watchdog.h"

#include <esp_err.h>
#include <esp_task_wdt.h>

#include "log/log.h"

namespace aqualink {

namespace {
constexpr const char* kTag = "wdt";
}

bool watchdog_begin(uint32_t timeout_s) {
  const esp_err_t err = esp_task_wdt_init(timeout_s, true);
  if (err != ESP_OK) {
    LOG_E(kTag, "init failed err=%d", static_cast<int>(err));
    return false;
  }
  LOG_I(kTag, "armed timeout_s=%u panic=1", static_cast<unsigned>(timeout_s));
  return true;
}

bool watchdog_subscribe() {
  const esp_err_t err = esp_task_wdt_add(nullptr);
  // Already subscribed is fine: the Arduino core may have added the loop task.
  if (err != ESP_OK && err != ESP_ERR_INVALID_ARG) {
    LOG_E(kTag, "subscribe failed err=%d", static_cast<int>(err));
    return false;
  }
  return true;
}

void watchdog_feed() { esp_task_wdt_reset(); }

}  // namespace aqualink

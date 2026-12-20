// SPDX-License-Identifier: MIT
//
// BENCH ONLY (task BN-08). The header says why.

#include "bench/bench.h"

#include <Arduino.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include <cstdlib>
#include <cstring>

#include "app/warm_boot.h"
#include "service/ota_esp.h"

namespace aqualink::bench {

bool handle(const char* line, void (*reply)(const char*)) {
  if (std::strncmp(line, "bench", 5) != 0) return false;
  const char* what = line[5] == ' ' ? line + 6 : "";
  if (std::strcmp(what, "panic confirm") == 0) {
    abort();
  } else if (std::strcmp(what, "iwdt confirm") == 0) {
    portDISABLE_INTERRUPTS();
    for (;;) {
    }
  } else if (std::strcmp(what, "twdt confirm") == 0) {
    // Joins the watchdog the product armed (board/watchdog.cpp), then never feeds it.
    esp_task_wdt_add(nullptr);
    for (;;) vTaskDelay(pdMS_TO_TICKS(100));
  } else if (std::strcmp(what, "corrupt confirm") == 0) {
    warm_boot::bench_corrupt_record();
    esp_restart();
  } else if (std::strcmp(what, "rollback confirm") == 0) {
    ota::roll_back();  // restarts even with nothing to roll back to
  } else {
    reply("BENCH BUILD: bench panic|iwdt|twdt|corrupt|rollback confirm");
  }
  return true;
}

}  // namespace aqualink::bench

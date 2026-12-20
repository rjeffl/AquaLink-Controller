// SPDX-License-Identifier: MIT
//
// AquaLink: boot. Tasks FW-01, FW-05, FW-06.
//
// setup() puts every relay in a known state first, off unless a warm reset holds it (FR-A7,
// FR-A8, app/warm_boot.h), brings the board up, reads the RTC, arms
// the watchdog (FR-A4) and hands over to the five tasks (app/tasks.h, PRD §7.2). The
// Arduino loop task then ends.

#include <Arduino.h>
#include <esp_system.h>

#include <ctime>

#include "app/tasks.h"
#include "app/warm_boot.h"
#include "board/board_stamplc.h"
#include "board/spi_bus.h"
#include "board/watchdog.h"
#include "clock/clock.h"
#include "log/log.h"
#include "logic/controller.h"

namespace {

const char* reset_reason_name(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "power_on";
    case ESP_RST_EXT:       return "external_pin";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:  return "task_watchdog";
    case ESP_RST_WDT:       return "other_watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_SDIO:      return "sdio";
    default:                return "unknown";
  }
}

// Contract §3.1 `device.boot_reason`, simplified.
aqualink::controller::BootReason boot_reason(esp_reset_reason_t r) {
  using aqualink::controller::BootReason;
  switch (r) {
    case ESP_RST_POWERON:  return BootReason::PowerOn;
    case ESP_RST_SW:       return BootReason::Software;
    case ESP_RST_PANIC:    return BootReason::Panic;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return BootReason::Watchdog;
    case ESP_RST_BROWNOUT: return BootReason::Brownout;
    default:               return BootReason::Other;
  }
}

uint32_t clock_ms() { return millis(); }

// Never blocks for long: setTxTimeoutMs(1) below drops what a full or absent USB host can't
// take.
void serial_sink(const char* line, size_t len) {
  Serial.write(reinterpret_cast<const uint8_t*>(line), len);
}

}  // namespace

void setup() {
  // FR-A7: the relays before anything else runs. A CPU reset doesn't reset the expanders, so
  // this is what turns a relay off after a watchdog or panic, or keeps it on (FR-A8).
  const aqualink::warm::Boot& warm = aqualink::warm_boot::relays_first(esp_reset_reason());
  const aqualink::EarlyOffReport relays_off = aqualink::board_early_off_result();

  // 4 KB, not the core's 256 bytes, so a console reply of a dozen lines goes into the ring
  // in one call and never waits on the host. Set before begin(), which keeps it. begin()
  // also puts the USB interrupt on this core (1); tasks.cpp says why that matters.
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  // 1, not 0. In the core's HWCDC::write, 0 makes the no-progress retry counter wrap, so with
  // a USB host plugged in but not reading the port, a write waits 1 ms at a time for good
  // and the calling task trips the watchdog (FW-19 bench, 2026-12-09). With 1, the first
  // stalled write marks CDC disconnected and later writes are dropped until a host reads.
  Serial.setTxTimeoutMs(1);
  delay(200);  // USB CDC enumeration on a cold boot, before the first line

  aqualink::log::set_clock(clock_ms);
  aqualink::log::set_sink(serial_sink);

  LOG_I("boot", "aqualink version=%s git=%s", AQUALINK_VERSION, AQUALINK_GIT);
  LOG_I("boot", "reset=%s", reset_reason_name(esp_reset_reason()));
  auto good = [](aqualink::EarlyOff e) {
    return e == aqualink::EarlyOff::Ok || e == aqualink::EarlyOff::Held;
  };
  if (good(relays_off.dc) && good(relays_off.ac)) {
    LOG_I("boot", "relays_off=ok dc=%s ac=%s", aqualink::board_wire(relays_off.dc),
          aqualink::board_wire(relays_off.ac));
  } else {
    LOG_E("boot", "relays_off=failed dc=%s ac=%s", aqualink::board_wire(relays_off.dc),
          aqualink::board_wire(relays_off.ac));
  }

  LOG_I("boot", "warm uv_held=%d valve_held=%d spares_held=0x%02x resume=%d reason=%s", warm.start.hold_uv,
        warm.start.hold_valve, warm.hold_spares, warm.start.resume, aqualink::warm::wire(warm.reason));

  // setup() owns the internal I2C bus until the `io` task claims it.
  aqualink::board_i2c_claim();
  aqualink::spi_bus_init();
  aqualink::warm_boot::board_start();
  bool ac_on = true;
  if (aqualink::board_read_ac_relay(&ac_on)) {
    LOG_I("boot", "ac_relay=%s", ac_on ? "on" : "off");
  } else {
    LOG_E("boot", "ac_relay=unreadable");
  }

  // The RTC keeps UTC. A reading before 2025 (backup lost) leaves the wall unknown.
  int64_t rtc_unix = 0;
  std::tm tm{};
  if (aqualink::board_rtc_get(&tm)) {
    rtc_unix = aqualink::clock::unix_from_utc(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                                              tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (rtc_unix < aqualink::clock::kMinPlausibleUnix) rtc_unix = 0;
  }

  static const char* const kBootPage[] = {"AquaLink", AQUALINK_VERSION, AQUALINK_GIT};
  aqualink::board_show(kBootPage, sizeof(kBootPage) / sizeof(kBootPage[0]));

  // FR-A4, armed before the tasks start: each subscribes itself.
  aqualink::watchdog_begin();
  aqualink::app::begin_log_queue();
  aqualink::app::start(boot_reason(esp_reset_reason()), rtc_unix,
                       AQUALINK_VERSION "+g" AQUALINK_GIT, warm);
  LOG_I("boot", "ready");
}

void loop() {
  // The five tasks do the work; the Arduino loop task has none.
  vTaskDelete(nullptr);
}

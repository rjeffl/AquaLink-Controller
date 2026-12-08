// SPDX-License-Identifier: MIT
//
// AquaLink: boot, banner and the boot page. Task FW-01.
//
// FW-01 brings the board up and logs; nothing here moves water. FW-05 adds the AC module to
// the relays-off write, the watchdog and input debounce; FW-06 adds the five tasks (§7.2).
// Until then loop() stands in for the `io` task: it reads and debounces the inputs at
// 25 Hz and logs changes, with every relay held off.

#include <Arduino.h>
#include <esp_system.h>

#include "board/board_stamplc.h"
#include "board/debounce.h"
#include "board/spi_bus.h"
#include "board/watchdog.h"
#include "log/log.h"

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

aqualink::debounce::Debouncer g_inputs;

uint32_t clock_ms() { return millis(); }

// Never blocks: setTxTimeoutMs(0) below drops what a full or absent USB host can't take.
void serial_sink(const char* line, size_t len) {
  Serial.write(reinterpret_cast<const uint8_t*>(line), len);
}

}  // namespace

void setup() {
  // FR-A7: relays off before anything else runs. A CPU reset doesn't reset the expander,
  // so this write is what makes "valve closed" true after a watchdog or panic.
  const aqualink::EarlyOffReport relays_off = aqualink::board_relays_off_early();

  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  delay(200);  // USB CDC enumeration on a cold boot, before the first line

  aqualink::log::set_clock(clock_ms);
  aqualink::log::set_sink(serial_sink);

  LOG_I("boot", "aqualink version=%s git=%s", AQUALINK_VERSION, AQUALINK_GIT);
  LOG_I("boot", "reset=%s", reset_reason_name(esp_reset_reason()));
  if (relays_off.dc == aqualink::EarlyOff::Ok && relays_off.ac == aqualink::EarlyOff::Ok) {
    LOG_I("boot", "relays_off=ok dc=ok ac=ok");
  } else {
    LOG_E("boot", "relays_off=failed dc=%s ac=%s", aqualink::board_wire(relays_off.dc),
          aqualink::board_wire(relays_off.ac));
  }

  // setup() owns the internal I2C bus until the `io` task claims it (FW-06).
  aqualink::board_i2c_claim();
  aqualink::spi_bus_init();
  aqualink::board_begin();
  aqualink::board_ac_begin();
  bool ac_on = true;
  if (aqualink::board_read_ac_relay(&ac_on)) {
    LOG_I("boot", "ac_relay=%s", ac_on ? "on" : "off");
  } else {
    LOG_E("boot", "ac_relay=unreadable");
  }

  // IN5-IN8 read 0 until their direction register is written (GateLink, 2026-10-24).
  // DI 5 is the valve-branch sense, so write it now; FW-06 moves this into the io task.
  uint8_t port1 = 0;
  if (aqualink::board_redirect_port1_inputs(&port1)) {
    LOG_I("boot", "in5_8_redirect=ok port1=0x%02x", port1);
  } else {
    LOG_E("boot", "in5_8_redirect=failed");
  }

  static const char* const kBootPage[] = {"AquaLink", AQUALINK_VERSION, AQUALINK_GIT,
                                          "FW-01 scaffold"};
  aqualink::board_show(kBootPage, sizeof(kBootPage) / sizeof(kBootPage[0]));

  // FR-A4, armed last: board_begin() takes its time on a cold boot.
  aqualink::watchdog_begin();
  aqualink::watchdog_subscribe();
  LOG_I("boot", "ready");
}

void loop() {
  static uint32_t last_sensors = 0;
  static uint32_t seen_seq     = 0;
  const uint32_t  now          = millis();

  uint8_t raw = 0;
  if (aqualink::board_read_inputs(&raw)) {
    g_inputs.sample(raw);
  } else {
    g_inputs.readFailed();
  }
  if (g_inputs.changeSeq() != seen_seq) {
    seen_seq = g_inputs.changeSeq();
    LOG_I("io", "inputs levels=0x%02x valid=0x%02x raw=0x%02x", g_inputs.levels(),
          g_inputs.valid(), raw);
  }

  if (now - last_sensors >= 60000) {
    last_sensors = now;
    const aqualink::BoardSensors s = aqualink::board_read_sensors();
    LOG_I("board", "temp_c10=%d bus_mv=%u i2c_refused=%u", s.temp_c10, s.bus_mv,
          static_cast<unsigned>(aqualink::board_i2c_violations()));
  }

  aqualink::watchdog_feed();
  delay(1000 / aqualink::debounce::kIoRateHz);
}

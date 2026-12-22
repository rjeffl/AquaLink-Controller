// SPDX-License-Identifier: MIT
//
// Relay state through a warm reset, on the device (FR-A8). Task FW-23. SAFETY-CRITICAL.

#include "app/warm_boot.h"

#include <esp_attr.h>
#include <esp_timer.h>
#ifdef AQUALINK_BENCH
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

#include <cstdlib>

#include "log/log.h"
#include "logic/spare_io.h"

#ifndef AQUALINK_SIM
#define AQUALINK_SIM 0
#endif

namespace aqualink::warm_boot {

namespace {

constexpr const char* kTag = "warm";

// Past the controller's own limit (warm::kValidateS), so it acts only if the tasks don't run.
constexpr uint64_t kBackstopUs = 12ull * 1000 * 1000;

// Kept through a CPU reset. Garbage after a power loss, which the record's CRC catches.
RTC_NOINIT_ATTR uint8_t g_mem[warm::kMemLen];

warm::Boot         g_boot;
esp_timer_handle_t g_backstop = nullptr;

warm::Kind kind(esp_reset_reason_t r) {
  if (AQUALINK_SIM) return warm::Kind::Cold;
  switch (r) {
    case ESP_RST_SW:       return warm::Kind::Planned;
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return warm::Kind::Crash;
    default:               return warm::Kind::Cold;  // anything unknown too
  }
}

// The relay expander's bits that this boot holds.
uint8_t held_dc() { return spare::dc_mask(g_boot.start.hold_valve, g_boot.hold_spares); }

// abort(), not esp_restart(): that runs shutdown handlers, which a hung boot could block.
void on_backstop(void*) {
  warm::Record r;
  if (!warm::load(g_mem, &r)) r = g_boot.record;
  r.force_off = true;
  warm::save(g_mem, r);
  abort();
}

// The record in RTC memory already shows UV off and Relay 1 on, for which decide() holds neither.
void on_test_backstop(void*) { abort(); }

}  // namespace

const warm::Boot& relays_first(esp_reset_reason_t reason) {
  const warm::Kind k = kind(reason);
  warm::Record     rec;
  const bool       have = !AQUALINK_SIM && warm::load(g_mem, &rec);
  if (k == warm::Kind::Cold) {
    board_relays_off_early();
    g_boot = warm::decide(have ? &rec : nullptr, k, warm::Latches{});
  } else {
    const RelayLatches on = board_latches_early();
    g_boot = warm::decide(have ? &rec : nullptr, k,
                          warm::Latches{on.ok, on.ac, (on.dc & spare::kValveBit) != 0,
                                        static_cast<uint8_t>(on.dc & spare::kRelayBits)});
    board_relays_write_early(held_dc(), g_boot.start.hold_uv);
  }
  warm::save(g_mem, g_boot.record);

  if (g_boot.held()) {
    esp_timer_create_args_t args{};
    args.callback = on_backstop;
    args.name     = "warm";
    if (esp_timer_create(&args, &g_backstop) != ESP_OK ||
        esp_timer_start_once(g_backstop, kBackstopUs) != ESP_OK) {
      // No backstop, no hold. The bus is closed now; board_start() turns the relays off.
      warm::drop(&g_boot, warm::Reason::NotValidated);
      warm::save(g_mem, g_boot.record);
    }
  }
  return g_boot;
}

void board_start() {
  const uint8_t hold_dc = held_dc();
  const bool    hold_ac = g_boot.start.hold_uv;
  board_begin(hold_dc != 0, hold_ac);
  const bool ac_ok = board_ac_begin(hold_ac);
  if (!g_boot.held()) return;
  // Every relay, held or not: one that should have gone off and didn't counts too.
  const RelayLatches on = board_read_latches();
  if (ac_ok && on.ok && on.ac == hold_ac && on.dc == hold_dc) return;

  warm::drop(&g_boot, warm::Reason::Mismatch);
  warm::save(g_mem, g_boot.record);
  stop_backstop();
  const bool dc_off = board_write_relays(0);
  const bool ac_off = board_ac_begin();
  LOG_E(kTag, "held relays changed in start-up: all off dc=%d ac=%d", dc_off, ac_off);
}

#ifdef AQUALINK_BENCH
namespace {
volatile bool g_bench_no_save = false;
}
void bench_corrupt_record() {
  g_bench_no_save = true;
  vTaskDelay(pdMS_TO_TICKS(200));  // past a save already under way in the logic task
  for (uint8_t& b : g_mem) b ^= 0x5A;
}
#endif

void save(const warm::Record& r) {
#ifdef AQUALINK_BENCH
  if (g_bench_no_save) return;
#endif
  // A simulation build asks for relays it never drives.
  if (!AQUALINK_SIM) warm::save(g_mem, r);
}

void test_backstop(bool alone) {
  static esp_timer_handle_t timer   = nullptr;
  static bool               running = false;
  if (alone == running) return;
  if (timer == nullptr) {
    esp_timer_create_args_t args{};
    args.callback = on_test_backstop;
    args.name     = "iltest";
    if (esp_timer_create(&args, &timer) != ESP_OK) {
      timer = nullptr;
      LOG_E(kTag, "no interlock test backstop");  // tried again on the next pass
      return;
    }
  }
  if (alone && esp_timer_start_once(timer, uint64_t{kTestBackstopMs} * 1000) != ESP_OK) return;
  if (!alone) esp_timer_stop(timer);
  running = alone;
}

void stop_backstop() {
  if (g_backstop == nullptr) return;
  esp_timer_stop(g_backstop);
  esp_timer_delete(g_backstop);
  g_backstop = nullptr;
}

}  // namespace aqualink::warm_boot

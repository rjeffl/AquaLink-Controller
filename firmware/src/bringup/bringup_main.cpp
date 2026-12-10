// SPDX-License-Identifier: MIT
//
// AquaLink bench bring-up tool. Task BN-01.
//
// BENCH ONLY. Built by env:stamplc_bringup, flashed over USB, never signed for OTA. It
// drives every relay directly from a USB serial command, with no interlock, no fault
// latch and no watchdog. The valve's hardware chain (Viqua NO -> Relay 1) still applies,
// but on the bench Relay 1 drives the dummy load. Reflash env:stamplc before the panel
// leaves the bench.
//
// It exercises what BN-01 lists: display, buttons, buzzer, relays K1-K4, the AC module
// relay, DI 1-8, INA226, LM75, RTC, and a scan of the internal I2C bus. `gpio` and `adc`
// help with the GPIO.EXT check (RISK-9) on pins the board does not already use.
//
// Every relay is written off at boot and on `off`. Type `help` at 115200 baud.

#include <Arduino.h>
#include <M5StamPLC.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <esp_attr.h>
#include <esp32s3/rtc.h>
#include <soc/gpio_struct.h>
#include <Wire.h>

#include <cstdio>
#include <cstring>
#include <ctime>

#include "board/board_stamplc.h"
#include "board/spi_bus.h"
#include "log/log.h"

namespace {

using namespace aqualink;

uint32_t clock_ms() { return millis(); }

void print_pre_reset();  // BN-02, below

// The RTC timer keeps counting through a CPU reset; RTC_NOINIT memory keeps its contents.
// `reset` stores the time it fired, so the next boot can report reset-to-relays-off.
RTC_NOINIT_ATTR uint32_t g_rst_magic;
RTC_NOINIT_ATTR uint64_t g_rst_rtc_us;
constexpr uint32_t kRstMagic = 0xB2B2B202;
int64_t g_reset_to_off_us = -1;

void serial_sink(const char* line, size_t len) {
  Serial.write(reinterpret_cast<const uint8_t*>(line), len);
}

uint8_t g_relays = 0;     // K1-K4 latch as last written
bool    g_ac     = false; // AC module relay as last written
bool    g_watch  = false; // stream DI and button changes

// ESP32-S3 pins the StamPLC already uses (M5StamPLC pin_config.h), plus USB (19, 20),
// the flash and strapping pins. `gpio` and `adc` refuse them.
bool pin_reserved(int pin) {
  static const int kUsed[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 12, 13, 14,
                              15, 19, 20, 21, 26, 27, 28, 29, 30, 31, 32, 39, 42, 43,
                              44, 45, 46};
  for (int p : kUsed) if (p == pin) return true;
  return pin < 0 || pin > 48;
}

void print_inputs(uint8_t raw) {
  Serial.printf("DI  1..8 = ");
  for (int i = 0; i < 8; ++i) Serial.printf("%d", (raw >> i) & 1);
  Serial.printf("  (raw 0x%02X)\n", raw);
}

void cmd_status() {
  uint8_t raw = 0;
  if (board_read_inputs(&raw)) print_inputs(raw); else Serial.println("DI  read failed");

  bool ac = false;
  const bool ac_ok = board_read_ac_relay(&ac);
  Serial.printf("REL K1..K4 = %d%d%d%d  AC = %s\n", g_relays & 1, (g_relays >> 1) & 1,
                (g_relays >> 2) & 1, (g_relays >> 3) & 1,
                ac_ok ? (ac ? "on" : "off") : "unreadable");

  const BoardSensors s = board_read_sensors();
  if (s.temp_c10 == INT16_MIN) Serial.println("LM75   no reading");
  else Serial.printf("LM75   %d.%d C\n", s.temp_c10 / 10, abs(s.temp_c10 % 10));
  if (s.bus_mv == UINT16_MAX) Serial.println("INA226 bus no reading");
  else Serial.printf("INA226 bus %u mV\n", s.bus_mv);
  if (s.shunt_ua == INT32_MIN) Serial.println("INA226 shunt no reading");
  else Serial.printf("INA226 shunt %ld uA\n", static_cast<long>(s.shunt_ua));

  std::tm tm{};
  if (board_rtc_get(&tm)) {
    Serial.printf("RTC    %04d-%02d-%02d %02d:%02d:%02d UTC\n", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
  } else {
    Serial.println("RTC    read failed");
  }
  Serial.printf("I2C violations %lu\n", static_cast<unsigned long>(board_i2c_violations()));
}

void cmd_scan() {
  // The internal bus, as M5Unified left it after board_begin().
  Serial.print("I2C internal:");
  int found = 0;
  for (uint8_t a = 1; a < 0x7F; ++a) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { Serial.printf(" 0x%02X", a); ++found; }
  }
  Serial.printf("  (%d found)\n", found);
}

void cmd_dump() {
  uint8_t d[kExpanderDumpLen];
  if (!board_dump_expander(d)) { Serial.println("dump failed"); return; }
  Serial.print("AW9523B 00-07,10-13:");
  for (uint8_t b : d) Serial.printf(" %02X", b);
  Serial.println();
}

void set_relays(uint8_t mask) {
  if (board_write_relays(mask)) g_relays = mask;
  else Serial.println("relay write: no ack");
}

void all_off() {
  set_relays(0);
  if (board_write_ac_relay(false)) g_ac = false;
  else Serial.println("AC relay write: no ack");
}

void cmd_rtc_set(const char* arg) {
  // rtc YYYY-MM-DD HH:MM:SS, UTC.
  std::tm tm{};
  if (std::sscanf(arg, "%d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                  &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) {
    Serial.println("usage: rtc YYYY-MM-DD HH:MM:SS  (UTC)");
    return;
  }
  // M5StamPLC's RTC driver takes the struct tm directly.
  tm.tm_year -= 1900;
  tm.tm_mon -= 1;
  M5StamPLC.RX8130.setTime(&tm);
  Serial.println("RTC set");
}

void cmd_gpio(int pin, const char* how) {
  if (pin_reserved(pin)) { Serial.printf("GPIO %d is used by the board; refused\n", pin); return; }
  if (!std::strcmp(how, "in")) {
    pinMode(pin, INPUT);
    Serial.printf("GPIO %d = %d\n", pin, digitalRead(pin));
  } else if (!std::strcmp(how, "1") || !std::strcmp(how, "0")) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, how[0] == '1');
    Serial.printf("GPIO %d driven %c\n", pin, how[0]);
  } else {
    Serial.println("usage: gpio <pin> in|0|1");
  }
}

void cmd_adc(int pin) {
  if (pin_reserved(pin)) { Serial.printf("GPIO %d is used by the board; refused\n", pin); return; }
  if (pin < 1 || pin > 20) { Serial.println("ADC1/ADC2 pins are GPIO 1-20 on the S3"); return; }
  pinMode(pin, INPUT);
  uint32_t sum = 0;
  for (int i = 0; i < 64; ++i) sum += analogReadMilliVolts(pin);
  Serial.printf("ADC GPIO %d = %lu mV (mean of 64)\n", pin, static_cast<unsigned long>(sum / 64));
}

void help() {
  Serial.println(
      "BN-01 bring-up (BENCH ONLY: relays have no interlock)\n"
      "  status            DI, relays, LM75, INA226, RTC\n"
      "  scan              internal I2C bus scan\n"
      "  dump              AW9523B registers\n"
      "  port1 0|1         drive P1_4-P1_7 and read back (IN5-IN8 check)\n"
      "  redir             rewrite P1_4-P1_7 as inputs and read back\n"
      "  k<n> on|off       relay K1-K4\n"
      "  ac on|off         AC module relay\n"
      "  off               every relay off\n"
      "  watch on|off      print DI and button changes\n"
      "  beep [hz] [ms]    buzzer\n"
      "  lcd               draw the test page\n"
      "  bl on|off         backlight\n"
      "  rtc YYYY-MM-DD HH:MM:SS   set the RTC (UTC)\n"
      "  gpio <pin> in|0|1 a free ESP32 pin (GPIO.EXT check)\n"
      "  adc <pin>         read a free ADC pin in mV\n"
      "  reset sw|panic|wdt|twdt  CPU reset with the relays as they are (BN-02)\n"
      "  bn02              what the last boot found before the relays-off write");
}

void lcd_test() {
  static const char* const kPage[] = {"BN-01 BRING-UP", "Bench only", "Line 3 ......",
                                      "Line 4 ......"};
  board_show(kPage, sizeof(kPage) / sizeof(kPage[0]));
  board_show_line(5, "ALERT row (white on red)", true);
}

void handle(char* line) {
  char* cmd = std::strtok(line, " ");
  if (!cmd) return;
  char* a = std::strtok(nullptr, " ");
  char* rest = a ? a + std::strlen(a) + 1 : nullptr;
  auto on = [](const char* s) { return s && !std::strcmp(s, "on"); };
  auto is_onoff = [](const char* s) { return s && (!std::strcmp(s, "on") || !std::strcmp(s, "off")); };

  if (!std::strcmp(cmd, "help")) help();
  else if (!std::strcmp(cmd, "status")) cmd_status();
  else if (!std::strcmp(cmd, "scan")) cmd_scan();
  else if (!std::strcmp(cmd, "dump")) cmd_dump();
  else if (!std::strcmp(cmd, "port1") && a) {
    uint8_t p = 0;
    if (board_probe_port1(a[0] == '1', &p)) Serial.printf("port1 readback 0x%02X\n", p);
    else Serial.println("port1 probe failed");
  } else if (!std::strcmp(cmd, "redir")) {
    uint8_t p = 0;
    if (board_redirect_port1_inputs(&p)) Serial.printf("port1 readback 0x%02X\n", p);
    else Serial.println("redirect failed");
  } else if (cmd[0] == 'k' && cmd[1] >= '1' && cmd[1] <= '4' && !cmd[2] && is_onoff(a)) {
    const uint8_t bit = 1u << (cmd[1] - '1');
    set_relays(on(a) ? (g_relays | bit) : (g_relays & ~bit));
    cmd_status();
  } else if (!std::strcmp(cmd, "ac") && is_onoff(a)) {
    if (board_write_ac_relay(on(a))) g_ac = on(a); else Serial.println("AC relay write: no ack");
    cmd_status();
  } else if (!std::strcmp(cmd, "off")) { all_off(); cmd_status(); }
  else if (!std::strcmp(cmd, "watch") && is_onoff(a)) g_watch = on(a);
  else if (!std::strcmp(cmd, "beep")) {
    const uint16_t hz = a ? atoi(a) : 2000;
    const uint16_t ms = (rest && *rest) ? atoi(rest) : 200;
    board_beep(hz, ms);
  } else if (!std::strcmp(cmd, "lcd")) lcd_test();
  else if (!std::strcmp(cmd, "bl") && is_onoff(a)) board_set_backlight(on(a));
  else if (!std::strcmp(cmd, "rtc") && a) {
    // Re-join the date and time the tokenizer split.
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%s %s", a, rest ? rest : "");
    cmd_rtc_set(buf);
  } else if (!std::strcmp(cmd, "gpio") && a && rest) cmd_gpio(atoi(a), rest);
  else if (!std::strcmp(cmd, "adc") && a) cmd_adc(atoi(a));
  else if (!std::strcmp(cmd, "reset") && a) {
    Serial.printf("reset %s with K=0x%X AC=%d\n", a, g_relays, g_ac);
    Serial.flush();
    delay(50);
    g_rst_rtc_us = esp_rtc_get_time_us();
    g_rst_magic  = kRstMagic;
    if (!std::strcmp(a, "sw")) esp_restart();
    else if (!std::strcmp(a, "panic")) abort();
    else if (!std::strcmp(a, "wdt")) { portDISABLE_INTERRUPTS(); for (;;) {} }
    else if (!std::strcmp(a, "twdt")) {
      // The task watchdog as production arms it (board/watchdog.cpp): 3 s, panic on expiry.
      esp_task_wdt_init(3, true);
      esp_task_wdt_add(nullptr);
      for (;;) delay(10);
    }
    else Serial.println("usage: reset sw|panic|wdt|twdt");
  }
  else if (!std::strcmp(cmd, "bn02")) print_pre_reset();
  else Serial.println("? (help)");
}

// ---- BN-02: what a reset leaves behind ------------------------------------------------
// Read before anything writes: GPIO 3 (the expanders' reset line), whether each expander
// answers, and its output latch. Then the normal early write, then how long the AC
// module's expander takes to answer if it didn't.

struct PreReset {
  bool    gpio3_out_en = false, gpio3_level = false;
  bool    b_ack = false, ac_ack = false;
  uint8_t b_out0 = 0xFF, ac_out = 0xFF;
  int64_t early_us = 0;          // esp_timer at the early write's return
  int32_t ac_first_ack_ms = -1;  // after the early write; -1 = not needed or never
};
PreReset g_pre;

bool read_reg(uint8_t addr, uint8_t reg, uint8_t* v) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, static_cast<uint8_t>(1)) != 1) return false;
  *v = Wire.read();
  return true;
}

void pre_reset_probe() {
  g_pre.gpio3_out_en = (GPIO.enable >> STAMPLC_PIN_LCD_RST) & 1;
  g_pre.gpio3_level  = (GPIO.out >> STAMPLC_PIN_LCD_RST) & 1;
  if (!Wire.begin(STAMPLC_PIN_I2C_INTER_SDA, STAMPLC_PIN_I2C_INTER_SCL, 400000)) return;
  g_pre.b_ack  = read_reg(0x59, 0x02, &g_pre.b_out0);
  g_pre.ac_ack = read_reg(0x44, 0x05, &g_pre.ac_out);
  Wire.end();
}

void ac_wait_ack() {
  if (!Wire.begin(STAMPLC_PIN_I2C_INTER_SDA, STAMPLC_PIN_I2C_INTER_SCL, 400000)) return;
  const int64_t t0 = esp_timer_get_time();
  while (esp_timer_get_time() - t0 < 500000) {
    Wire.beginTransmission(0x44);
    if (Wire.endTransmission() == 0) {
      g_pre.ac_first_ack_ms = static_cast<int32_t>((esp_timer_get_time() - t0) / 1000);
      break;
    }
    delay(1);
  }
  Wire.end();
}

const char* reset_name(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power_on";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic";
    case ESP_RST_INT_WDT:  return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT:      return "other_watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    default:               return "other";
  }
}

void print_pre_reset() {
  Serial.printf("BN-02 reset=%s gpio3 out_en=%d level=%d\n", reset_name(esp_reset_reason()),
                g_pre.gpio3_out_en, g_pre.gpio3_level);
  Serial.printf("BN-02 before write: 0x59 %s out0=0x%02X  0x44 %s out=0x%02X\n",
                g_pre.b_ack ? "ack" : "no_ack", g_pre.b_out0, g_pre.ac_ack ? "ack" : "no_ack",
                g_pre.ac_out);
  Serial.printf("BN-02 early write done at %lld us after boot; ac first ack %ld ms after\n",
                static_cast<long long>(g_pre.early_us), static_cast<long>(g_pre.ac_first_ack_ms));
  if (g_reset_to_off_us >= 0) {
    Serial.printf("BN-02 reset command to relays-off write: %lld us\n",
                  static_cast<long long>(g_reset_to_off_us));
  }
}

}  // namespace

void setup() {
  pre_reset_probe();
  const EarlyOffReport off = board_relays_off_early();
  g_pre.early_us = esp_timer_get_time();
  if (g_rst_magic == kRstMagic) {
    g_reset_to_off_us = static_cast<int64_t>(esp_rtc_get_time_us() - g_rst_rtc_us);
    g_rst_magic = 0;
  }
  if (off.ac != EarlyOff::Ok) ac_wait_ack();
  // 4 KB, not the core's 256 bytes, so a long reply goes into the ring in one call and
  // never waits on the host (as main.cpp).
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  // 1, not 0. In the core's HWCDC::write, 0 makes the no-progress retry counter wrap, so with
  // a USB host plugged in but not reading the port, a write waits 1 ms at a time for good
  // and the calling task trips the watchdog (FW-19 bench, 2026-12-09). With 1, the first
  // stalled write marks CDC disconnected and later writes are dropped until a host reads.
  Serial.setTxTimeoutMs(1);
  delay(200);
  log::set_clock(clock_ms);
  log::set_sink(serial_sink);

  Serial.printf("\nAquaLink BN-01 bring-up, version %s. BENCH ONLY.\n", AQUALINK_VERSION);
  Serial.printf("relays_off dc=%s ac=%s\n", board_wire(off.dc), board_wire(off.ac));
  print_pre_reset();

  board_i2c_claim();
  spi_bus_init();
  board_begin();
  Serial.printf("ac_module=%s\n", board_ac_begin() ? "ok" : "no_answer");
  all_off();
  lcd_test();
  help();
  cmd_status();
  Serial.print("> ");
}

void loop() {
  static char line[96];
  static size_t n = 0;
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (n) {
        line[n] = 0;
        Serial.println();
        handle(line);
        n = 0;
        Serial.print("> ");
      }
    } else if (c == 0x08 || c == 0x7F) {  // backspace
      if (n) { --n; Serial.print("\b \b"); }
    } else if (c >= 0x20 && n < sizeof(line) - 1) {
      line[n++] = static_cast<char>(c);
      Serial.write(static_cast<uint8_t>(c));
    }
  }

  const uint8_t b = board_poll_buttons();
  if (b) {
    Serial.printf("\nbutton %s%s%s\n> ", (b & 1) ? "A " : "", (b & 2) ? "B " : "",
                  (b & 4) ? "C" : "");
    board_beep(2500, 40);
  }

  if (g_watch) {
    static uint8_t last = 0xFF;
    uint8_t raw = 0;
    if (board_read_inputs(&raw) && raw != last) {
      Serial.println();
      print_inputs(raw);
      Serial.print("> ");
      last = raw;
    }
  }
  delay(20);
}

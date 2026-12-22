// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Robert J. Lee
//
// The board layer over M5StamPLC. Copied from GateLink (THIRD-PARTY.md); task FW-01.
//
// Read the INSTALLED M5StamPLC headers under .pio/libdeps/, not GitHub: the published
// package has drifted from its main branch (wattcycle-reader's README).

#include "board_stamplc.h"

#include <M5StamPLC.h>
#include <SD.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <SPI.h>
#include <Wire.h>
#include <driver/gpio.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "board_pins.h"
#include "clock/clock.h"
#include "log/log.h"
#include "spi_bus.h"

namespace aqualink {
namespace {

// The case's bezel covers the panel's leftmost pixels, cutting the first character of a
// row drawn at x = 0. Half a character clears it (bench, 2026-10-02).
constexpr int32_t kInsetX = 6;

// The relay and input expander, "IO expander B" in M5StamPLC 1.2.0 (aw9523.h's default
// address). Relays are P0_0-P0_3; inputs are P0_4-P0_7 and P1_4-P1_7 (M5StamPLC.cpp).
constexpr uint8_t  kExpanderB  = 0x59;
constexpr uint8_t  kRegInput0  = 0x00;
constexpr uint8_t  kRegInput1  = 0x01;
constexpr uint8_t  kRegOutput0 = 0x02;
constexpr uint8_t  kRegOutput1 = 0x03;
constexpr uint8_t  kRegConfig0 = 0x04;  // 1 = input
constexpr uint8_t  kRegConfig1 = 0x05;  // 1 = input, AW9523B datasheet
constexpr uint8_t  kIn5To8Bits = 0xF0;  // P1_4-P1_7, the pins IN5-IN8 read through
constexpr uint32_t kI2cHz      = 400000;
constexpr uint8_t  kRelayBits  = 0x0F;

// The AC module's expander, PI4IOE5V6408 (M5StamPLC_AC.cpp). REL_EN is P2; P5-P7 are the
// module's status light, left at their reset default (high impedance, dark). Registers
// from the PI4IOE5V6408 datasheet, as M5Unified's PI4IOE5V6408_Class uses them.
constexpr uint8_t kAcExpander = 0x44;
constexpr uint8_t kAcRegId    = 0x01;  // device ID and control; reads nonzero
constexpr uint8_t kAcRegDir   = 0x03;  // 1 = output
constexpr uint8_t kAcRegOut   = 0x05;  // output latch
constexpr uint8_t kAcRegHiZ   = 0x07;  // 1 = high impedance
constexpr uint8_t kAcRelayBit = 0x04;  // P2, REL_EN

const char* kTag = "board";

bool          g_sd_up     = false;
EarlyOffReport g_early_off = {EarlyOff::Ok, EarlyOff::Ok};
bool          g_ac_up     = false;

// PRD §7.2: one task owns the internal I2C bus. setup() holds it until the `io` task
// claims it (FW-06). A call from any other task is refused and counted, never made.
TaskHandle_t g_i2c_owner      = nullptr;
uint32_t     g_i2c_violations = 0;

bool i2c_mine(const char* fn) {
  const TaskHandle_t me = xTaskGetCurrentTaskHandle();
  if (g_i2c_owner == nullptr || g_i2c_owner == me) return true;
  if (g_i2c_violations++ % 100 == 0) {
    LOG_E(kTag, "i2c refused fn=%s task=%s count=%u", fn, pcTaskGetName(me),
          static_cast<unsigned>(g_i2c_violations));
  }
  return false;
}

// A CPU reset in the middle of an I2C read can leave a device holding SDA low, waiting for
// clocks that never come. the `io` task reads the expander every pass, so a watchdog
// reset can land there. Clock SCL until SDA is released (nine clocks finish any byte),
// then send a STOP. A precaution: no stuck bus has been seen on the bench.
void i2c_bus_recover(int sda, int scl) {
  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, OUTPUT_OPEN_DRAIN);
  digitalWrite(scl, HIGH);
  delayMicroseconds(5);
  for (int i = 0; i < 9 && digitalRead(sda) == LOW; ++i) {
    digitalWrite(scl, LOW);
    delayMicroseconds(5);
    digitalWrite(scl, HIGH);
    delayMicroseconds(5);
  }
  pinMode(sda, OUTPUT_OPEN_DRAIN);
  digitalWrite(sda, LOW);
  delayMicroseconds(5);
  digitalWrite(sda, HIGH);  // SDA rising while SCL is high is a STOP
  delayMicroseconds(5);
  pinMode(sda, INPUT);
  pinMode(scl, INPUT);
}

// Writes one register, retrying 1 ms apart for up to 20 ms. After a chip reset the AC
// module's expander answers about 6 ms after GPIO 3 goes high, later than the AW9523B
// (BN-02, 2026-12-09); after a CPU reset both answer on the first try. The early write uses
// the core's Wire: it runs before M5StamPLC.begin() opens m5::In_I2C.
EarlyOff early_write(uint8_t addr, uint8_t reg, uint8_t value) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    if (attempt) delay(1);
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(value);
    if (Wire.endTransmission() == 0) return EarlyOff::Ok;
  }
  return EarlyOff::NoAck;
}

bool early_read(uint8_t addr, uint8_t reg, uint8_t* out) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    if (attempt) delay(1);
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) continue;
    if (Wire.requestFrom(addr, static_cast<uint8_t>(1)) != 1) continue;
    *out = static_cast<uint8_t>(Wire.read());
    return true;
  }
  return false;
}

// `read(addr, reg, &value)` is early_read() or m5::In_I2C's.
template <typename Read>
RelayLatches read_latches(Read read) {
  RelayLatches r;
  uint8_t out = 0, cfg = 0, ac_out = 0, ac_dir = 0, ac_hiz = 0;
  if (!read(kExpanderB, kRegOutput0, &out) || !read(kExpanderB, kRegConfig0, &cfg) ||
      !read(kAcExpander, kAcRegOut, &ac_out) || !read(kAcExpander, kAcRegDir, &ac_dir) ||
      !read(kAcExpander, kAcRegHiZ, &ac_hiz)) {
    return r;
  }
  r.ok = true;
  r.dc = static_cast<uint8_t>(out & ~cfg & kRelayBits);
  r.ac = (ac_out & ac_dir & ~ac_hiz & kAcRelayBit) != 0;
  return r;
}

bool g_early_bus = false;  // Wire is open on the internal bus

// Opens the bus and releases the expanders from reset.
void early_bus_begin() {
  // The internal bus's pins, from M5StamPLC's pin_config.h.
  i2c_bus_recover(STAMPLC_PIN_I2C_INTER_SDA, STAMPLC_PIN_I2C_INTER_SCL);
  // The core's Wire, released before M5StamPLC.begin() opens the port its own way.
  g_early_bus = Wire.begin(STAMPLC_PIN_I2C_INTER_SDA, STAMPLC_PIN_I2C_INTER_SCL, kI2cHz);
  // GPIO 3 is the LCD's reset, and it holds both IO expanders in reset too. A chip reset
  // (power-on, brownout, USB) leaves it undriven, and 0x43 and 0x59 do not answer until
  // M5GFX drives it high inside M5.begin() (bench, 2026-10-06). A CPU reset leaves it high,
  // and the expander keeps its latch. The level goes first: an output enabled while the pin's
  // latch is still low would reset both expanders, and drop a held relay.
  digitalWrite(STAMPLC_PIN_LCD_RST, HIGH);
  pinMode(STAMPLC_PIN_LCD_RST, OUTPUT);
  // A reset inside board_begin() can leave the pad frozen, at high.
  gpio_hold_dis(static_cast<gpio_num_t>(STAMPLC_PIN_LCD_RST));
  delay(2);
}

EarlyOffReport relays_write_early(uint8_t hold_dc, bool hold_ac) {
  if (!g_early_bus) return EarlyOffReport{EarlyOff::BusFailed, EarlyOff::BusFailed};
  // The latch alone, not the direction: a relay pin still configured as an output goes
  // low. M5GFX pulses GPIO 3 again inside M5.begin(), which resets the expander to its
  // defaults before io_expander_b_init() runs. That function sets each relay pin to an
  // output BEFORE it writes the pin low, so the latch's reset default decides whether a
  // relay closes for one I2C transaction. It does not: no contact closed through five
  // power cycles on a logic analyzer (bench, 2026-10-07).
  EarlyOffReport r;
  // K1-K4 share this latch, so one can be held while another goes off (FR-A8, FR-A9): one write,
  // in which a held relay's bit doesn't change.
  r.dc = early_write(kExpanderB, kRegOutput0, hold_dc & kRelayBits);
  if (r.dc == EarlyOff::Ok && hold_dc != 0) r.dc = EarlyOff::Held;
  // The AC relay: the latch alone, as above. A CPU reset (software, panic, interrupt or
  // task watchdog) leaves this expander's latch, REL_EN included, as it was: the relay stays
  // energized until this write (BN-02, 2026-12-09). After a chip reset GPIO 3 held it in
  // reset, so its pins are inputs at high impedance and the write changes nothing. A module
  // that isn't fitted (a bench without it) reads as no_ack, after the 20 ms of retries.
  r.ac = hold_ac ? EarlyOff::Held : early_write(kAcExpander, kAcRegOut, 0x00);
  Wire.end();
  g_early_bus = false;
  return r;
}

// M5StamPLC.begin() with a display config of our own, and io_expander_b_init() optional: it
// sets every relay pin to an input and then writes it low. The rest is begin()'s body in 1.2.0,
// without the features AquaLink leaves off. Its steps are protected, so this derived class
// names them; it adds no state.
struct HeldBegin : m5::M5_STAMPLC {
  static void run(m5::M5_STAMPLC& plc, const m5::M5Unified::config_t& cfg, bool expander_b) {
    M5.begin(cfg);
    (plc.*(&HeldBegin::i2c_init))();
    (plc.*(&HeldBegin::io_expander_a_init))();
    if (expander_b) (plc.*(&HeldBegin::io_expander_b_init))();
    (plc.*(&HeldBegin::lm75b_init))();
    (plc.*(&HeldBegin::ina226_init))();
    (plc.*(&HeldBegin::rx8130_init))();
  }
};

}  // namespace

EarlyOffReport board_relays_off_early() {
  early_bus_begin();
  return board_relays_write_early(0, false);
}

RelayLatches board_latches_early() {
  early_bus_begin();
  return g_early_bus ? read_latches(early_read) : RelayLatches{};
}

EarlyOffReport board_relays_write_early(uint8_t hold_dc, bool hold_ac) {
  return g_early_off = relays_write_early(hold_dc, hold_ac);
}

RelayLatches board_read_latches() {
  if (!i2c_mine(__func__)) return RelayLatches{};
  return read_latches([](uint8_t addr, uint8_t reg, uint8_t* out) {
    return m5::In_I2C.readRegister(addr, reg, out, 1, kI2cHz);
  });
}

EarlyOffReport board_early_off_result() { return g_early_off; }

const char* board_wire(EarlyOff r) {
  switch (r) {
    case EarlyOff::Ok:        return "ok";
    case EarlyOff::BusFailed: return "bus_failed";
    case EarlyOff::NoAck:     return "no_ack";
    case EarlyOff::Held:      return "held";
  }
  return "unknown";
}

void board_i2c_claim() {
  g_i2c_owner = xTaskGetCurrentTaskHandle();
  LOG_I(kTag, "i2c owner=%s", pcTaskGetName(g_i2c_owner));
}

uint32_t board_i2c_violations() { return g_i2c_violations; }

bool board_ac_begin(bool hold) {
  if (!i2c_mine(__func__)) return false;
  g_ac_up    = false;
  if (hold) {
    const RelayLatches r = board_read_latches();
    g_ac_up              = r.ok && r.ac;
    if (g_ac_up) {
      LOG_I(kTag, "ac_module relay=held");
    } else {
      LOG_E(kTag, "ac_module held relay is off, answered=%d", r.ok);
    }
    return g_ac_up;
  }
  uint8_t id = 0;
  uint8_t dir = 0;
  uint8_t hiz = 0;
  // Latch first, then drive: the pin never outputs a stale 1 (FR-A7's write did the same).
  const bool ok =
      m5::In_I2C.readRegister(kAcExpander, kAcRegId, &id, 1, kI2cHz) && id != 0 &&
      m5::In_I2C.writeRegister8(kAcExpander, kAcRegOut, 0x00, kI2cHz) &&
      m5::In_I2C.readRegister(kAcExpander, kAcRegHiZ, &hiz, 1, kI2cHz) &&
      m5::In_I2C.writeRegister8(kAcExpander, kAcRegHiZ,
                                static_cast<uint8_t>(hiz & ~kAcRelayBit), kI2cHz) &&
      m5::In_I2C.readRegister(kAcExpander, kAcRegDir, &dir, 1, kI2cHz) &&
      m5::In_I2C.writeRegister8(kAcExpander, kAcRegDir,
                                static_cast<uint8_t>(dir | kAcRelayBit), kI2cHz);
  g_ac_up = ok;
  if (ok) {
    LOG_I(kTag, "ac_module id=0x%02x relay=off", id);
  } else {
    LOG_E(kTag, "ac_module not answering at 0x%02x", kAcExpander);
  }
  return ok;
}

bool board_write_ac_relay(bool on) {
  if (!i2c_mine(__func__)) return false;
  // REL_EN alone is driven; the status-light pins are high impedance, so their latch bits
  // do nothing.
  return m5::In_I2C.writeRegister8(kAcExpander, kAcRegOut, on ? kAcRelayBit : 0x00, kI2cHz);
}

bool board_read_ac_relay(bool* on) {
  if (!i2c_mine(__func__)) return false;
  uint8_t out = 0;
  if (!m5::In_I2C.readRegister(kAcExpander, kAcRegOut, &out, 1, kI2cHz)) return false;
  *on = (out & kAcRelayBit) != 0;
  return true;
}

void board_begin(bool hold_dc, bool hold_ac) {
  // The global SPI gets the LCD/SD bus pins before M5StamPLC.begin(). SD.begin() would
  // otherwise start it on the board definition's defaults, G11-G13, one of which is the
  // internal I2C's SDA (GateLink bring-up).
  SPI.begin(kSpiSck, kSpiMiso, kSpiMosi, -1);
  // Every relay output stayed off through this, on a logic analyzer, across power cycles
  // and a watchdog reset (GateLink bench, 2026-10-07). BN-02 repeats it for AquaLink.
  const bool hold = hold_dc || hold_ac;
  if (hold) {
    // clear_display off starts the panel without its reset, but not always: in M5GFX 0.2.27 a
    // failed detection retries with the reset, and its scan for other boards drives GPIO 3. The
    // pad hold keeps the pin high whatever the library writes to it.
    const auto rst = static_cast<gpio_num_t>(STAMPLC_PIN_LCD_RST);
    gpio_hold_en(rst);
    auto cfg          = M5.config();
    cfg.clear_display = false;
    HeldBegin::run(M5StamPLC, cfg, !hold_dc);
    // The library may have left the pin low or an input behind the hold.
    digitalWrite(STAMPLC_PIN_LCD_RST, HIGH);
    pinMode(STAMPLC_PIN_LCD_RST, OUTPUT);
    gpio_hold_dis(rst);
  } else {
    M5StamPLC.begin();
  }
  // Lit, so the boot page shows.
  M5StamPLC.setBacklight(true);
  // The library's landscape default. GateLink turned it 180 degrees for its mounting;
  // AquaLink's orientation is set when BN-01 mounts the panel.

}

bool board_write_relays(uint8_t mask) {
  if (!i2c_mine(__func__)) return false;
  // Bits 4-7 of this latch belong to input pins, where the latch has no effect.
  return m5::In_I2C.writeRegister8(kExpanderB, kRegOutput0, mask & kRelayBits, kI2cHz);
}

bool board_read_inputs(uint8_t* raw) {
  if (!i2c_mine(__func__)) return false;
  uint8_t port[2] = {};
  if (!m5::In_I2C.readRegister(kExpanderB, kRegInput0, port, sizeof(port), kI2cHz)) {
    return false;
  }
  *raw = static_cast<uint8_t>((port[0] >> 4) | (port[1] & 0xF0));
  return true;
}

bool board_probe_port1(bool level, uint8_t* port1) {
  if (!i2c_mine(__func__)) return false;
  uint8_t cfg = 0;
  uint8_t out = 0;
  if (!m5::In_I2C.readRegister(kExpanderB, kRegConfig1, &cfg, 1, kI2cHz) ||
      !m5::In_I2C.readRegister(kExpanderB, kRegOutput1, &out, 1, kI2cHz)) {
    return false;
  }

  // Set the output latch before the direction, so the pins never drive the old latch value.
  const uint8_t want = static_cast<uint8_t>(level ? (out | kIn5To8Bits)
                                                  : (out & ~kIn5To8Bits));
  bool ok = m5::In_I2C.writeRegister8(kExpanderB, kRegOutput1, want, kI2cHz) &&
            m5::In_I2C.writeRegister8(kExpanderB, kRegConfig1,
                                      static_cast<uint8_t>(cfg & ~kIn5To8Bits), kI2cHz);

  // The AW9523B's input register reads the pin, not the latch, so this is the pin's state.
  if (ok) ok = m5::In_I2C.readRegister(kExpanderB, kRegInput1, port1, 1, kI2cHz);

  // Restore both registers whatever happened above: the `io` task reads these pins every pass.
  const bool restored = m5::In_I2C.writeRegister8(kExpanderB, kRegConfig1, cfg, kI2cHz) &&
                        m5::In_I2C.writeRegister8(kExpanderB, kRegOutput1, out, kI2cHz);
  return ok && restored;
}

bool board_redirect_port1_inputs(uint8_t* port1) {
  if (!i2c_mine(__func__)) return false;
  uint8_t cfg = 0;
  if (!m5::In_I2C.readRegister(kExpanderB, kRegConfig1, &cfg, 1, kI2cHz)) return false;
  // The same value the register already reads back. The write is what the pins need.
  if (!m5::In_I2C.writeRegister8(kExpanderB, kRegConfig1,
                                 static_cast<uint8_t>(cfg | kIn5To8Bits), kI2cHz)) {
    return false;
  }
  return m5::In_I2C.readRegister(kExpanderB, kRegInput1, port1, 1, kI2cHz);
}

bool board_dump_expander(uint8_t (&out)[kExpanderDumpLen]) {
  if (!i2c_mine(__func__)) return false;
  return m5::In_I2C.readRegister(kExpanderB, 0x00, out, 8, kI2cHz) &&
         m5::In_I2C.readRegister(kExpanderB, 0x10, out + 8, 4, kI2cHz);
}

uint8_t board_poll_buttons() {
  if (!i2c_mine(__func__)) return 0;
  M5StamPLC.update();
  // M5's own buttons, not M5StamPLC.BtnA-C. Those are references copied from M5 in a global
  // constructor, and are null if the link order constructs M5StamPLC first (2026-12-19).
  uint8_t pressed = 0;
  if (M5.BtnA.wasPressed()) pressed |= 0x01;
  if (M5.BtnB.wasPressed()) pressed |= 0x02;
  if (M5.BtnC.wasPressed()) pressed |= 0x04;
  return pressed;
}

BoardSensors board_read_sensors() {
  // The library returns floats with no failure flag; a NaN is the only failure it can show.
  BoardSensors s;
  if (!i2c_mine(__func__)) return s;
  const float t = M5StamPLC.getTemp();
  if (std::isfinite(t)) s.temp_c10 = static_cast<int16_t>(std::lround(t * 10.0f));
  const float v = M5StamPLC.getPowerVoltage();
  if (std::isfinite(v) && v >= 0.0f) s.bus_mv = static_cast<uint16_t>(std::lround(v * 1000.0f));
  // The library calls this the "IO socket output current" (M5StamPLC.h).
  const float a = M5StamPLC.getIoSocketOutputCurrent();
  if (std::isfinite(a)) s.shunt_ua = static_cast<int32_t>(std::lround(a * 1000000.0f));
  return s;
}

bool board_rtc_get(std::tm* out) {
  std::memset(out, 0, sizeof(*out));
  if (!i2c_mine(__func__)) return false;
  M5StamPLC.getRtcTime(out);
  return out->tm_year != 0 || out->tm_mday != 0;
}

bool board_rtc_set(const std::tm& utc) {
  if (!i2c_mine(__func__)) return false;
  std::tm t = utc;
  M5StamPLC.setRtcTime(&t);
  std::tm back{};
  if (!board_rtc_get(&back)) return false;
  auto unix_of = [](const std::tm& m) {
    return clock::unix_from_utc(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min,
                                m.tm_sec);
  };
  const int64_t diff = unix_of(back) - unix_of(utc);
  return diff >= 0 && diff <= 2;
}

void board_show(const char* const* lines, size_t count) {
  SpiLock lock;
  auto& d = M5StamPLC.Display;
  d.fillScreen(TFT_BLACK);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.setTextDatum(top_left);
  d.setTextSize(2);  // 12x16 pixels a character
  for (size_t i = 0; i < count; ++i) {
    d.drawString(lines[i], kInsetX, static_cast<int32_t>(i * 16));
  }
}

void board_show_line(size_t row, const char* text, bool alert) {
  SpiLock lock;
  auto& d = M5StamPLC.Display;
  const int32_t  y  = static_cast<int32_t>(row * 16);
  const uint16_t bg = alert ? TFT_RED : TFT_BLACK;
  d.fillRect(0, y, d.width(), 16, bg);
  d.setTextColor(TFT_WHITE, bg);
  d.setTextDatum(top_left);
  d.setTextSize(2);
  d.drawString(text, kInsetX, y);
}

void board_beep(uint16_t freq_hz, uint16_t ms) { M5StamPLC.tone(freq_hz, ms); }

void board_set_backlight(bool on) {
  if (!i2c_mine(__func__)) return;
  M5StamPLC.setBacklight(on);
}

void board_set_status_light(bool r, bool g, bool b) {
  if (!i2c_mine(__func__)) return;
  M5StamPLC.setStatusLight(r ? 255 : 0, g ? 255 : 0, b ? 255 : 0);
}

bool board_sd_begin() {
  SpiLock lock;
  if (!g_sd_up) g_sd_up = SD.begin(kSdCs, SPI, 4000000);
  return g_sd_up;
}

bool board_sd_append(const char* path, const char* line) {
  SpiLock lock;
  if (!g_sd_up) return false;
  File f = SD.open(path, FILE_APPEND, true);  // true: makes the path's directories
  if (!f) return false;
  const size_t n  = std::strlen(line);
  const bool   ok = f.write(reinterpret_cast<const uint8_t*>(line), n) == n &&
                  f.write(static_cast<uint8_t>('\n')) == 1;
  f.close();
  return ok;
}

int64_t board_sd_size(const char* path) {
  SpiLock lock;
  if (!g_sd_up || !SD.exists(path)) return -1;
  File f = SD.open(path, FILE_READ);
  if (!f) return -1;
  const int64_t n = static_cast<int64_t>(f.size());
  f.close();
  return n;
}

size_t board_sd_read_at(const char* path, uint32_t offset, uint8_t* out, size_t cap) {
  SpiLock lock;
  if (!g_sd_up) return 0;
  File f = SD.open(path, FILE_READ);
  if (!f) return 0;
  const size_t n = f.seek(offset) ? f.read(out, cap) : 0;
  f.close();
  return n;
}

bool board_sd_list(const char* dir, void (*entry)(const char* name, uint32_t size, bool is_dir)) {
  // The lock is held entry by entry, because `entry` prints, and the console may block.
  File root;
  {
    SpiLock lock;
    if (!g_sd_up) return false;
    root = SD.open(dir, FILE_READ);
    if (!root || !root.isDirectory()) return false;
  }
  for (;;) {
    char     name[64];
    uint32_t size   = 0;
    bool     is_dir = false;
    {
      SpiLock lock;
      File    f = root.openNextFile();
      if (!f) break;
      std::strncpy(name, f.name(), sizeof(name) - 1);
      name[sizeof(name) - 1] = '\0';
      size                   = static_cast<uint32_t>(f.size());
      is_dir                 = f.isDirectory();
      f.close();
    }
    entry(name, size, is_dir);
  }
  SpiLock lock;
  root.close();
  return true;
}

void board_sd_rotate(const char* path, const char* old_path) {
  SpiLock lock;
  if (!g_sd_up) return;
  if (SD.exists(old_path)) SD.remove(old_path);
  SD.rename(path, old_path);
}

bool board_sd_mount(bool remount) {
  SpiLock lock;
  if (remount && g_sd_up) {
    SD.end();
    g_sd_up = false;
  }
  if (!g_sd_up) g_sd_up = SD.begin(kSdCs, SPI, 4000000);
  return g_sd_up;
}

namespace {

// `path` with ".tmp" appended, for board_sd_replace() and its reader.
bool tmp_path(const char* path, char* out, size_t cap) {
  const int w = std::snprintf(out, cap, "%s.tmp", path);
  return w > 0 && static_cast<size_t>(w) < cap;
}

size_t read_whole(const char* path, char* out, size_t cap) {
  if (!SD.exists(path)) return 0;
  File f = SD.open(path, FILE_READ);
  if (!f) return 0;
  const size_t size = f.size();
  const size_t n    = size <= cap ? f.read(reinterpret_cast<uint8_t*>(out), size) : 0;
  f.close();
  return n == size ? n : 0;
}

}  // namespace

size_t board_sd_read(const char* path, char* out, size_t cap) {
  SpiLock lock;
  if (!g_sd_up) return 0;
  const size_t n = read_whole(path, out, cap);
  if (n > 0 || SD.exists(path)) return n;
  char tmp[48];
  return tmp_path(path, tmp, sizeof(tmp)) ? read_whole(tmp, out, cap) : 0;
}

bool board_sd_replace(const char* path, const char* text, size_t n) {
  SpiLock lock;
  char    tmp[48];
  if (!g_sd_up || !tmp_path(path, tmp, sizeof(tmp))) return false;
  File f = SD.open(tmp, FILE_WRITE);  // "w": truncates
  if (!f) return false;
  const bool wrote = f.write(reinterpret_cast<const uint8_t*>(text), n) == n;
  f.close();
  if (!wrote) return false;
  if (SD.exists(path) && !SD.remove(path)) return false;
  return SD.rename(tmp, path);
}

}  // namespace aqualink

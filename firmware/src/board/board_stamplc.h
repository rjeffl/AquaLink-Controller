// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Robert J. Lee
//
// The board layer: everything AquaLink reaches through the M5StamPLC library. Copied from
// GateLink's board_stamplc.* (THIRD-PARTY.md) by task FW-01 and free to diverge (D18).
// Bench and engineering-log citations below are GateLink's, on the same board.
//
// FW-05 adds the AC module's expander (PI4IOE5V6408 at 0x44, REL_EN) to the boot-time
// relays-off write (FR-A7), its driver (FR-UV1), and the internal bus's owner check.
//
// TWO BUSES, TWO RULES.
//   Internal I2C - the relay and input expander, the buttons' expander, the AC module's
//     expander, INA226, LM75 and RTC. The `io` task is the only caller once tasks run (PRD
//     §7.2). Whether M5Unified's I2C class locks is not established, so nothing else
//     touches the bus: every "`io` task only" function below refuses a call from any task
//     but the one that last called board_i2c_claim(), and counts it.
//   SPI - the LCD and the microSD. Every call here that reaches them takes the SpiLock
//     (spi_bus.h) itself.

#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>


namespace aqualink {

// PRD FR-A7. Writes 0 to both relay latches before anything else runs: the AW9523B's
// (K1-K4) and the AC module expander's (REL_EN, the Viqua's power). A CPU reset (watchdog,
// panic, software) does not reset the AW9523B, so a reset in the middle of a pulse leaves
// the relay energized until this write. A chip reset holds the AW9523B in reset through
// GPIO 3, which this releases first. setup() calls this first.
enum class EarlyOff : uint8_t { Ok, BusFailed, NoAck, Held };  // Held: kept on (FR-A8)
struct EarlyOffReport {
  EarlyOff dc;  // AW9523B at 0x59, K1-K4
  EarlyOff ac;  // PI4IOE5V6408 at 0x44, the AC relay
};
EarlyOffReport board_relays_off_early();
const char*    board_wire(EarlyOff r);  // "ok" | "bus_failed" | "no_ack" | "held"

// FR-A8, after a CPU reset: what the expanders' pins are driving. A relay is on if its pin is
// an output with its latch high.
struct RelayLatches {
  bool    ok = false;  // both expanders answered
  uint8_t dc = 0;      // bit n is K(n+1)
  bool    ac = false;
};
// The same write in two halves, for a boot that may hold a relay: read, then write off every
// relay that isn't held. board_relays_write_early() must follow. Both run in under 1 ms when
// the expanders answer.
RelayLatches   board_latches_early();
// `hold_dc` has the bits of the K relays to keep on, which must be on already: the write leaves
// them as they are and turns the rest off.
EarlyOffReport board_relays_write_early(uint8_t hold_dc, bool hold_ac);

// What the boot-time write returned, for a console that attaches after the banner has gone:
// a power-on reset with USB unplugged leaves no banner to read.
EarlyOffReport board_early_off_result();

// The calling task becomes the internal I2C bus's only user. setup() calls it before
// board_begin(); the `io` task calls it once at its start (FW-06).
void     board_i2c_claim();
// Calls refused because another task held the bus. Nonzero is a bug.
uint32_t board_i2c_violations();

// SPI on the board's LCD/SD pins, then M5StamPLC.begin(): the internal I2C bus, both IO
// expanders, the LM75, INA226 and RTC, and the panel. Then the backlight on.
//
// M5GFX pulses GPIO 3, the panel's reset, and that resets both relay expanders. With a relay
// held (FR-A8) the pin is frozen high through it. With `hold_dc`, meaning any of K1-K4 is held,
// the relay expander isn't set up again, because the library's setup makes every relay pin an
// input first. Read the latches back afterwards: BN-08 proves this on the hardware.
void board_begin(bool hold_dc = false, bool hold_ac = false);

// ---- `io` task only ---------------------------------------------------------------------

// FR-UV1. Checks the AC module answers, then makes REL_EN an output, latch first so it
// starts low. False if the module doesn't answer; the relay functions then fail too.
// With `hold` (FR-A8) it writes nothing, and is false unless REL_EN is driven high.
bool board_ac_begin(bool hold = false);

// Both expanders' relay pins as they are now. Not ok if either doesn't answer.
RelayLatches board_read_latches();

// The AC module relay: the Viqua's mains (FR-UV1). One I2C write. False on no acknowledge.
bool board_write_ac_relay(bool on);

// The AC relay's output latch as read back, for the boot log and BN-02.
bool board_read_ac_relay(bool* on);

// Bit n drives K(n+1). One I2C write of the whole latch, so two relays never change on
// separate transactions. Returns false if the expander did not acknowledge.
bool board_write_relays(uint8_t mask);

// IN1-IN8 as bits 0-7, at the opto's output level. Returns false on an I2C failure, and
// leaves *raw unchanged.
bool board_read_inputs(uint8_t* raw);

// The input and relay expander's registers 0x00-0x07 and 0x10-0x13, in that order: input,
// output, direction, interrupt enable, then ID, GCR and the two LED-mode registers. The
// bench's check on IN5-IN8, which read 0 while IN1-IN4 read (engineering log, 2026-10-11).
// Returns false on an I2C failure.
constexpr size_t kExpanderDumpLen = 12;
bool board_dump_expander(uint8_t (&out)[kExpanderDumpLen]);

// Drives P1_4-P1_7, the expander pins IN5-IN8 read through, as outputs at `level`, reads
// the input register back, then restores them to inputs. The bench test that tells the two
// remaining candidates apart on a board whose IN5-IN8 never read (engineering log,
// 2026-10-24): a readback that follows the drive confines the fault to the opto output
// stages PC5-PC8, and one that stays 0 puts it at P1_4-P1_7 themselves.
//
// Safe on the wired board. Each pin reaches its opto emitter through R38, 1 kOhm, with
// R30's 5.1 kOhm to ground, so driving 3.3 V costs about 0.54 mA
// (StamPLC-el3h4-input-analysis).
//
// *port1 takes the whole input register, so the caller sees the unused lower nibble too.
// Returns false on an I2C failure, having tried to restore the direction either way.
bool board_probe_port1(bool level, uint8_t* port1);

// Writes P1_4-P1_7's direction as inputs again, without driving them, and reads the input
// register back. The pins report pin state only once the direction register is written,
// though it already reads back as input, so a boot that loses that write leaves IN5-IN8
// stuck at 0 (engineering log, 2026-10-24). This says whether the write alone is the fix,
// which board_probe_port1()'s output phase would otherwise mask.
bool board_redirect_port1_inputs(uint8_t* port1);

// Reads the three front buttons. Bit 0 is A, 1 is B, 2 is C; a bit is set once per press.
uint8_t board_poll_buttons();

// Sentinels, not zero, for a reading the board could not take.
struct BoardSensors {
  int16_t  temp_c10 = INT16_MIN;   // LM75, 0.1 degC
  uint16_t bus_mv   = UINT16_MAX;  // INA226 bus voltage
  // INA226 shunt current, in uA: whole mA hid the carrier's 2.4 mA draw under the part's
  // ~1 mA offset (measurement M12, engineering log 2026-10-06).
  int32_t  shunt_ua = INT32_MIN;
};
BoardSensors board_read_sensors();

bool board_rtc_get(std::tm* out);

// Sets the RTC, which keeps UTC. False if it doesn't read back within 2 s of `utc` (FW-11).
bool board_rtc_set(const std::tm& utc);

// ---- any task -------------------------------------------------------------------------

// Clears the panel and draws `count` lines from the top, under the SpiLock.
void board_show(const char* const* lines, size_t count);

// Redraws one line of the panel, row 0 at the top, and leaves the rest as it was. `alert`
// draws it white on red (FR-UI2). Under the SpiLock.
void board_show_line(size_t row, const char* text, bool alert = false);

// Non-blocking: the buzzer runs on a LEDC timer.
void board_beep(uint16_t freq_hz, uint16_t ms);

// The backlight alone; the panel stays initialised. It sits on IO expander 0, on the
// internal I2C bus, so only the `io` task calls this.
void board_set_backlight(bool on);

// The RGB status light, each color on or off. On the same expander, so the `io` task only.
void board_set_status_light(bool r, bool g, bool b);

// Mounts the card under the SpiLock. FAT32 only; the core's FatFs has no exFAT
// (engineering log, 2026-10-06).
bool board_sd_begin();

// Appends one line to a file on the card, under the SpiLock. False if the card is not
// mounted or the write fell short.
bool board_sd_append(const char* path, const char* line);

// A file's size, under the SpiLock, or -1 with no card mounted or no such file.
int64_t board_sd_size(const char* path);

// Up to `cap` bytes from `offset`, opening and closing the file under one SpiLock. 0 at the
// end of the file, with no card mounted, or on a failed read.
size_t board_sd_read_at(const char* path, uint32_t offset, uint8_t* out, size_t cap);

// Calls `entry` for each file in `dir`, under the SpiLock. False with no card mounted or no
// such directory.
bool board_sd_list(const char* dir, void (*entry)(const char* name, uint32_t size, bool is_dir));

// Replaces `old_path` with `path`, for a log's rotation, under the SpiLock. A failure leaves
// the log appending where it was.
void board_sd_rotate(const char* path, const char* old_path);

// Mounts the card, unmounting it first when `remount` is set, under the SpiLock. A card
// pulled and put back answers only after SD.end() and a fresh SD.begin().
bool board_sd_mount(bool remount);

// A whole file into `out`, under the SpiLock. Bytes read, or 0 when the card is not
// mounted, there is no file, or it does not fit `cap`. Falls back to `path`.tmp when
// `path` is missing, which is where board_sd_replace() leaves a file it was cut off
// replacing.
size_t board_sd_read(const char* path, char* out, size_t cap);

// Replaces a file with `n` bytes, under the SpiLock: writes `path`.tmp, removes `path`,
// renames. FAT has no atomic replace, so a power loss leaves the old file or the new
// one, never half of either. False when any step fell short.
bool board_sd_replace(const char* path, const char* text, size_t n);

}  // namespace aqualink

// SPDX-License-Identifier: MIT
//
// What each relay does through a warm reset (FR-A7, FR-A8, D32, RISK-16). Task FW-23.
// SAFETY-CRITICAL.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). app/warm_boot.* holds the RTC memory, and
// board_stamplc.* the relays.
//
// A CPU reset (software, panic, watchdog) leaves both expanders' latches as they were. Firmware
// saves a checked record on every logic tick, in RTC memory, which such a reset keeps and a
// power loss doesn't. At boot, before anything else runs, decide() reads the record, the kind
// of reset and the latches, and says which relays hold. Everything it isn't sure of goes off:
// - **A chip reset** (power-on, brownout, USB): `cold_boot`.
// - **No valid record**, or one from another version: `no_record`.
// - **The third crash within kCrashWindowS**: `crash_loop`, whatever the settings. Both modes go
//   off too, so nothing comes back until a command or a panel enable. Planned restarts don't
//   count.
// - **A boot that never validated** (kValidateS, or the backstop timer): `not_validated`.
// - **The latches don't match the record**, K2-K4 included, or can't be read: `mismatch`.
// - **A safety latch**: the valve closes; UV may hold, since a latch never turns UV off.
// - **An interlock test** (FR-UV9): UV is off and Relay 1 on, so the valve closes, as whenever UV
//   doesn't hold. The test ends inconclusive.
// The panel lock (FR-A10) is carried too, in case flash didn't keep it. So are an off and a close in
// force (Carry::uv_kept_off, valve_kept_shut), whether or not UV holds, through every case above that
// has a valid record. A record made without one never claims either: there, flash decides.
// The safety latches are carried the same way (FR-UV7), a chip reset that leaves the record valid
// included. The record can only add a latch to what flash has, never remove one.
// The spare relays K2-K4 (FR-A9, FW-26) have no setting: a record that passes all that holds them
// as they were, whatever happens to UV and the valve, and every case above turns them off.
// The Viqua's contact stays in series with the valve whatever this code does (R-LEGACY-1).

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"
#include "logic/interlock.h"

namespace aqualink::warm {

inline constexpr uint32_t kCrashWindowS = 600;  // FR-A8: the third crash in 10 minutes
inline constexpr size_t   kPriorCrashes = 2;
inline constexpr uint32_t kNoCrash      = UINT32_MAX;
inline constexpr uint32_t kValidateS    = 10;   // FR-A8: from boot

enum class Kind : uint8_t { Cold, Planned, Crash };
enum class Reason : uint8_t { None, ColdBoot, NoRecord, Mismatch, Latched, NotValidated, CrashLoop };
enum class UvDid : uint8_t { Off, Held };
enum class ValveDid : uint8_t { Closed, Reopening, Reopened, Held };
const char* wire(Reason r);  // contract §3.1 `reset.reason`; "" for None (publish null)
const char* wire(UvDid v);
const char* wire(ValveDid v);

struct Record {
  config::UvReset    uv_reset    = config::UvReset::Hold;
  config::ValveReset valve_reset = config::ValveReset::Reopen;
  uint8_t            latches     = 0;      // interlock::Interlock::latchMask()
  bool               force_off   = false;  // this boot didn't validate in time
  uint32_t           crash_age_s[kPriorCrashes] = {kNoCrash, kNoCrash};  // newest first
  uint8_t            spares      = 0;      // K2-K4 that are on, as spare::kRelayBits
  interlock::Carry   carry;
};

// Two slots, so a reset in the middle of a write leaves the other one whole. Layout in the .cpp.
inline constexpr size_t kSlotLen = 48;
inline constexpr size_t kMemLen  = 2 * kSlotLen;
// The newest valid slot. False if neither is.
bool load(const uint8_t* mem, Record* out);
// Writes over the other slot.
void save(uint8_t* mem, const Record& r);

// The expanders' outputs as found at boot: a relay is on if its pin is an output driven high.
struct Latches {
  bool ok       = false;  // both expanders answered
  bool uv_on    = false;
  bool valve_on = false;
  uint8_t spares = 0;     // K2-K4, as spare::kRelayBits
};

struct Boot {
  interlock::Start start;
  uint8_t          hold_spares = 0;  // K2-K4 that are on and stay on. Not the interlock's business
  Reason           reason = Reason::ColdBoot;
  Record           record;  // to save at once, so a second reset before the first tick is right

  bool held() const { return start.hold_uv || hold_spares != 0; }
};

// `rec` is nullptr without a valid one.
Boot decide(const Record* rec, Kind kind, const Latches& now_on);
// A held relay was found off, or can't be trusted, after decide(): everything off.
void drop(Boot* b, Reason why);

// Crash ages `s` seconds on. Those past the window are forgotten.
void age(uint32_t (&crash_age_s)[kPriorCrashes], uint32_t s);

}  // namespace aqualink::warm

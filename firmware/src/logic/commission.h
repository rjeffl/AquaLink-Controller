// SPDX-License-Identifier: MIT
//
// The commissioning hooks (FR-C4): the pump's running current and start profile, the tank's drawdown,
// and the away decay baseline. Task FW-17. `K` and `n` come from stepping the flow (Phase 3).
//
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// logic/controller owns the Drawdown and calls it from the logic task under its mutex. The other two
// are sensors/pump's and logic/leaks' own baselines: here they're only put into words.
//
// - **Drawdown** (FR-HA9) is what Droplet measured from a pump stop to the next start. It waits for a stop
//   that it sees, so a measurement begun with the pump off starts at the next one.
//   - Each interval counts by the share of it that lies between the two, since Droplet reports up to 45 s
//     apart. Hold the draw steady around the start and the stop for the best figure.
//   - Anything unknown, a volume that was missed, the hydrant toggle or an unmetered draw spoils it. It
//     then says why and waits for the next stop.
//   - The result is in RAM and the log, and in the event ring when it's asked for. A new measurement
//     replaces it.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "comms/droplet.h"
#include "logic/diagnostics.h"
#include "logic/leaks.h"
#include "sensors/pump.h"

namespace aqualink::commission {

enum class Hook : uint8_t { Pump, Drawdown, Decay };
const char* wire(Hook h);

class Drawdown {
 public:
  enum class State : uint8_t { Idle, Waiting, Measuring, Closing };

  struct Inputs {
    uint32_t        t_ms    = 0;
    int8_t          pump_on = -1;   // 1, 0, or -1 unknown
    droplet::View   droplet{};
    float           p1_psi  = NAN;
    bool            spoiled = false;  // the hydrant toggle or an unmetered draw
  };
  struct Result {
    bool     have  = false;
    float    gal   = 0;
    uint32_t dur_s = 0;
    float    p1_stop_psi = NAN, p1_start_psi = NAN;
  };

  void start();
  void cancel(const char* why);  // the result stays
  void tick(const Inputs& in);

  State         state() const { return state_; }
  const Result& result() const { return result_; }
  const char*   note() const { return note_; }  // why the last attempt was spoiled, or ""
  float         soFar() const { return gal_ + last_gal_; }

 private:
  void spoil(const char* why);
  bool interval(const Inputs& in);  // adds the newest. False: a volume was missed

  State    state_ = State::Idle;
  Result   result_{};
  const char* note_ = "";
  int8_t   was_on_ = -1;
  uint32_t seq_ = 0;
  uint32_t from_ms_ = 0, to_ms_ = 0;  // the stop and the start
  uint32_t end_ms_  = 0;              // the newest interval's end
  float    p1_stop_ = NAN, p1_start_ = NAN;
  float    gal_ = 0, last_gal_ = 0;   // without the newest interval, and its own
};

// Line `i` of each hook's report: what it has recorded. Line 0 is the summary. False past the last.
bool show_pump(const pump::View& v, const diagnostics::Sample* s, size_t n, size_t i, char* out,
               size_t cap);
bool show_drawdown(const Drawdown& d, size_t i, char* out, size_t cap);
bool show_decay(const leaks::View& v, size_t i, char* out, size_t cap);

}  // namespace aqualink::commission

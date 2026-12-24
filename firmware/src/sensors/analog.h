// SPDX-License-Identifier: MIT
//
// The Waveshare's shared health: is it being read, and is the 5 V transducer rail in range
// (FR-P1, FR-P4; contract §5.4 `modbus_comm` and `transducer_rail`). Task FW-09.
//
// ARDUINO-FREE: builds under env:native (FR-DX4).
//
// Kept apart from sensors/pressure because those two alerts belong to several features
// (`pressure`, `pump`, `temperature`). logic/controller runs this while any of them measures.
//
// - **Feed.** next_frame() turns each good poll into one Frame. Every frame has to reach
//   sample() in order: at 25 Hz, a mailbox read by the 2 Hz logic task would lose most of them.
// - **CommLost**: no good read for over kCommFailMs. Also every channel unchanged for
//   ai_frozen_s with the rail in range: the module answers but has stopped converting (RISK-1).
//   Live count noise changes some channel many times a second (BN-06).
// - **RailOut**: at once, because nothing can be converted. The alert waits kFaultMs.
// - Both end after kRecoverMs without a fault, so a loose wire doesn't flap.

#pragma once

#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "comms/modbus.h"
#include "config/config.h"
#include "logic/alerts.h"

namespace aqualink::analog {

// Waveshare inputs, 0-based (PRD §6.2).
inline constexpr uint8_t kAiP1   = 0;
inline constexpr uint8_t kAiP2   = 1;
inline constexpr uint8_t kAiRail = 2;

inline constexpr uint16_t kRailMinMv = 4500;  // FR-P4
inline constexpr uint16_t kRailMaxMv = 5500;
inline constexpr uint32_t kFaultMs   = 1000;  // FR-P4: "sustained beyond 1 s"
inline constexpr uint32_t kRecoverMs = 1000;

// One good FC04 read.
struct Frame {
  uint32_t t_ms;                         // the io pass's millis()
  uint16_t mv[modbus::ws::kChannels];
  uint8_t  fresh;                        // channels whose value changed (FR-P1)
};
// True, with the frame, if the view holds a good read newer than *seen_ok. Start it at 0.
bool next_frame(const modbus::View& v, uint32_t* seen_ok, Frame* out);

// Carries a 32-bit millisecond tick past its 49.7-day wrap. A tick slightly in the past, from
// a task that queued it, leaves the time where it is.
class Ticks {
 public:
  uint64_t to(uint32_t t_ms);
  uint64_t now() const { return now_; }

 private:
  bool     started_ = false;
  uint64_t now_     = 0;
};

enum class Status : uint8_t { Waiting, Ok, RailOut, CommLost };  // Waiting: no read yet

class FrontEnd {
 public:
  FrontEnd(const config::Config& cfg, alerts::AlertSink& alerts) : cfg_(cfg), alerts_(alerts) {}

  void sample(const Frame& f);
  // Each logic tick, after the frames that arrived.
  void tick(uint32_t t_ms, clock::Now now);
  // Its features went `off`: resolves its alerts and forgets everything. Call it at the
  // change itself. A feature switched off and on between ticks would otherwise lose an alert
  // that's still true, because the registry drops it and only a change raises it again.
  void stop(clock::Now now);
  // A feature that wants the rail alert has started while others kept this running. The registry
  // dropped the alert while none did, so the next tick() raises it again if it's still true.
  void rewatchRail() { rail_alert_ = false; }

  Status   status() const;
  uint64_t timeMs() const { return ticks_.now(); }
  bool     haveRail() const { return have_ && !comm_lost_; }
  uint16_t railMv() const { return rail_mv_; }

 private:
  bool stale(uint64_t t);

  const config::Config& cfg_;
  alerts::AlertSink&    alerts_;
  Ticks    ticks_;
  bool     started_ = false;
  bool     have_    = false;
  uint64_t start_ = 0, last_ok_ = 0, last_change_ = 0;
  uint16_t rail_mv_ = 0;

  bool     comm_lost_ = false, frozen_ = false, comm_recovering_ = false;
  uint64_t comm_good_since_ = 0;
  bool     rail_out_ = false, rail_recovering_ = false;
  uint64_t rail_bad_since_ = 0, rail_good_since_ = 0;
  bool     comm_alert_ = false, rail_alert_ = false;
};

}  // namespace aqualink::analog

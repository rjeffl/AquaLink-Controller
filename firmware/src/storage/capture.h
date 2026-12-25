// SPDX-License-Identifier: MIT
//
// High-rate capture to the flash `storage` partition (FR-DX3). Task FW-17, in FW-33's slot.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). Nothing here reaches the interlock.
//
// Three parts:
// - **Recorder**, in logic/controller, on the logic task under its mutex: starts, takes each Waveshare
//   frame, and ends. It never touches flash.
// - **Pipe**, inside it: the frames on their way to the `store` task, and what the two tell each other.
//   One writer, one reader and no lock, so neither waits for the other.
// - **Files**, on the `store` task, which alone writes flash (PRD §7.2): saves, lists, reads and deletes.
//
// - **What's saved** is each good read as it came: its time and all 8 inputs in mV. A read that failed or
//   was lost on the way leaves a gap in the times. Frames the pipe had no room for are counted too.
// - **A capture ends** at its window, at `capture stop`, when `pressure`, `pump` and `temperature` are all
//   off, before a planned restart, or on a flash error. What it has by then is kept.
// - **One at a time.** A start is refused while one runs or is still being saved, while no feature
//   reads the Waveshare, and if the window doesn't fit in the space left. Nothing old is overwritten:
//   delete a capture to make room. The event and log rings are outside the region.
// - **After a power cut** a capture is still listed, as `cut`, without its last second or so.
// - **The bench data reset** (FR-C9) leaves captures, as it does the event and log rings.
// - **Flash work waits for the interlock test** (`allow_flash`): an erase holds up both cores for about
//   45 ms. The pipe holds kPipeFrames, which outlasts the test's 10 s.
//
// Format: 256-byte pages, each with its own CRC. A capture is a run of whole sectors: a page
// about it, pages of frames, and a page about its end. Page 0 of every sector names the capture and its
// place in it, so the scan at boot needs no directory. Deleting erases the first sector, without which
// the rest is free space.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "clock/clock.h"
#include "sensors/analog.h"
#include "storage/flash_ring.h"

namespace aqualink::capture {

inline constexpr uint32_t kWindowMinS     = 5;
inline constexpr uint32_t kWindowMaxS     = 1800;
inline constexpr uint32_t kWindowDefaultS = 300;  // FR-DX3
inline constexpr uint32_t kRateHz         = 25;
inline constexpr size_t   kPipeFrames     = 320;  // 12.8 s
inline constexpr size_t   kMaxCaptures    = 16;

// How it ended. Stored in flash: never renumber.
enum class End : uint8_t {
  None       = 0,  // still running
  Window     = 1,
  Stopped    = 2,
  FeatureOff = 3,
  Restart    = 4,
  Full       = 5,
  FlashError = 6,
  Cut        = 7,  // power or a reset. Never written: there's no end page
};
const char* wire(End e);  // "window" | "stopped" | "feature_off" | ...

struct View {
  bool     running = false;
  uint32_t frames  = 0;  // of the running or latest capture since boot
  uint32_t id       = 0;  // 0: none since boot
  uint32_t window_s = 0;
  uint32_t dropped  = 0;
  End      end      = End::None;
};

struct Rec {
  uint32_t t_fresh;                // ms since the start << 8 | Frame::fresh
  uint16_t mv[modbus::ws::kChannels];
};
static_assert(sizeof(Rec) == 20, "stored in flash");

struct Meta {
  uint32_t window_s   = 0;
  int64_t  start_unix = 0;  // 0: wall clock unknown
  uint32_t start_mono = 0;
};

class Pipe {
 public:
  // --- the logic task ---
  bool     idle() const { return state_.load(std::memory_order_acquire) == State::Idle; }
  uint32_t roomS() const { return room_s_.load(std::memory_order_relaxed); }  // the longest window that fits
  uint32_t nextId() const { return next_id_.load(std::memory_order_relaxed); }
  End      failed() const { return failed_.load(std::memory_order_acquire); }  // None: no
  void     open(const Meta& m);
  bool     push(const Rec& r);  // false: no room
  void     close(End why, uint32_t dropped);

  // --- the store task ---
  bool        active() const { return !idle(); }
  bool        ending() const { return state_.load(std::memory_order_acquire) == State::Ending; }
  const Meta& meta() const { return meta_; }  // while active()
  End         end() const { return end_; }    // these two while ending()
  uint32_t    dropped() const { return dropped_; }
  bool        pop(Rec* r);
  size_t      waiting() const;
  void        fail(End why) { failed_.store(why, std::memory_order_release); }
  void        finish() { state_.store(State::Idle, std::memory_order_release); }  // saved
  void        space(uint32_t room_s, uint32_t next_id);

 private:
  enum class State : uint8_t { Idle, Recording, Ending };
  std::atomic<State>    state_{State::Idle};
  std::atomic<End>      failed_{End::None};
  std::atomic<uint32_t> head_{0}, tail_{0};
  std::atomic<uint32_t> room_s_{0}, next_id_{0};
  Meta                  meta_{};
  End                   end_     = End::None;
  uint32_t              dropped_ = 0;
  Rec                   buf_[kPipeFrames];
};

// Why a start was refused. Contract §4.7's words where it has one.
enum class Refused : uint8_t { No, Disabled, Busy, Full };

class Recorder {
 public:
  // `measuring`: a feature reads the Waveshare. The window is within its limits already.
  Refused start(uint32_t window_s, bool measuring, clock::Now now);
  bool    end(End why);  // false: none is running

  void sample(const analog::Frame& f);
  void tick(uint32_t t_ms, clock::Now now);
  void stop(clock::Now) { end(End::FeatureOff); }
  bool forget(clock::Now) { return true; }  // captures stay
  View  view() const { return view_; }
  Pipe& pipe() { return pipe_; }

 private:
  uint32_t since(uint32_t t_ms);

  View     view_{};
  bool     timed_    = false;  // start_ms_ is set, by the first frame or tick
  uint32_t start_ms_ = 0;
  Pipe     pipe_;
};

// Line `i` of `capture show`. False past the last.
bool show(const View& v, size_t i, char* out, size_t cap);

// A saved capture.
struct Info {
  uint32_t id = 0;
  uint16_t first = 0, sectors = 0;  // within the region
  uint16_t pages = 0;               // of frames
  End      end = End::None;
  uint32_t frames = 0, dropped = 0;
  uint32_t dur_ms = 0;  // to the last frame
  Meta     meta{};
};
// "7 start=... window_s=300 s=300.0 frames=7500 dropped=0 end=window".
void format(const Info& c, char* out, size_t cap);

class Files {
 public:
  // From `base`, which is sector-aligned, to the end of the flash.
  Files(storage::FlashRegion& flash, uint32_t base) : flash_(flash), base_(base) {}

  // Finds what's there. False if the region can't be used: every start is then refused.
  bool begin(Pipe& p);
  // Each store pass. At most one sector erase and kPagesPerPass page writes.
  void service(Pipe& p, bool allow_flash);

  size_t      count() const { return n_; }
  const Info& at(size_t i) const { return list_[i]; }  // oldest first
  uint32_t    roomS() const;

  enum class Del : uint8_t { Ok, NotFound, Busy, Failed };  // Busy: being saved or read
  Del remove(uint32_t id, Pipe& p);

  // One download at a time, as CSV: `t_ms,fresh,ai1..ai8`, mV, with `#` lines around it.
  bool startRead(uint32_t id);  // false: no such capture, or it's still being saved
  bool reading() const { return read_id_ != 0; }
  void cancelRead() { read_id_ = 0; }
  // Whole lines, as many as fit, NUL-terminated. False at the end. `cap` 128 or more.
  bool nextChunk(char* out, size_t cap, size_t* len);

  static constexpr size_t   kPage         = 256;
  static constexpr size_t   kRecsPerPage  = 12;
  static constexpr size_t   kPagesPerPass = 4;
  static constexpr uint32_t kSectorPages  = storage::kSectorBytes / kPage;

 private:
  enum class Type : uint8_t { Meta = 1, Frames = 2, End = 3 };
  struct Page {
    uint32_t crc;  // of the rest
    uint32_t id;
    uint16_t index;  // within the capture
    Type     type;
    uint8_t  count;
    uint32_t magic;
    union {
      Rec      recs[kRecsPerPage];
      uint32_t words[60];
    };
  };
  static_assert(sizeof(Page) == kPage, "one flash page");

  uint32_t sectors() const { return (flash_.size() - base_) / storage::kSectorBytes; }
  uint32_t addr(uint32_t sector, uint32_t page) const {
    return base_ + sector * storage::kSectorBytes + page * kPage;
  }
  bool     load(uint32_t sector, uint32_t page, Page* p);  // false if it isn't sound
  void     scan(uint32_t first);
  uint32_t gap(uint32_t need, uint32_t* at) const;  // the first of `need` sectors, or the largest
  void     openFile(Pipe& p);
  void     closeFile(Pipe& p);
  bool     put(Type t);  // writes out_ as the next page
  void     broken(Pipe& p, End why);
  void     publish(Pipe& p) { p.space(roomS(), next_id_); }
  Info*    find(uint32_t id);

  storage::FlashRegion& flash_;
  uint32_t              base_;
  bool                  ok_ = false;
  Info                  list_[kMaxCaptures];
  size_t                n_       = 0;
  uint32_t              next_id_ = 1;

  // The capture being saved: the last in the list.
  bool     writing_ = false, bad_ = false, erased_ = false;
  End      why_ = End::None;  // with bad_
  uint32_t reserved_ = 0;  // sectors
  uint32_t page_     = 0;  // the next to write
  Page     out_{};

  uint32_t read_id_ = 0;
  uint32_t r_page_ = 0, r_rec_ = 0, r_rows_ = 0, r_bad_ = 0;
  bool     r_loaded_ = false;
  Page     in_{};
};

}  // namespace aqualink::capture

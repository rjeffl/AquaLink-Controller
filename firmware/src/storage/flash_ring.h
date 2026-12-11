// SPDX-License-Identifier: MIT
//
// A ring of records on raw flash (FR-A2, FR-DX5, D29). Task FW-11.
//
// ARDUINO-FREE: builds under env:native. The device region is storage/flash_region_esp.
//
// No filesystem: a ring of 4 KB sectors, each a header and then records written end to end.
// When the last sector fills, the oldest is erased and reused, so wear is even and total
// flash use never grows.
//
// - Sector n (a number that only goes up) always sits at index n % sectors, so the head is
//   the valid header with the highest number and nothing else needs storing.
// - Every record carries its sequence number and a CRC. A write cut off by a reset or power
//   loss fails the CRC; begin() finds it, leaves the rest of that sector unused and goes on
//   in the next one. Records already written are never rewritten or moved.
// - Not thread-safe: one task owns a ring (`store`).

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::storage {

inline constexpr uint32_t kSectorBytes = 4096;

// NOR flash: erase() sets a whole sector to 0xFF, write() only clears bits.
class FlashRegion {
 public:
  virtual ~FlashRegion() = default;
  virtual uint32_t size() const = 0;
  virtual bool read(uint32_t off, void* out, size_t len) = 0;
  virtual bool write(uint32_t off, const void* data, size_t len) = 0;
  virtual bool erase(uint32_t off) = 0;  // the sector starting at `off`
};

class FlashRing {
 public:
  static constexpr size_t kMaxPayload = 176;

  // `base` is sector-aligned; `id` tells rings apart in their headers.
  FlashRing(FlashRegion& flash, uint32_t base, uint16_t sectors, uint8_t id)
      : flash_(flash), base_(base), sectors_(sectors), id_(id) {}

  // Finds the head after a boot. False if the region is too small or can't be read; append()
  // and reads then fail too.
  bool begin();

  // One record, 1 to kMaxPayload bytes. May erase a sector first.
  bool append(const void* data, size_t len);

  uint32_t nextSeq() const { return next_seq_; }  // the next record's number; the first is 1
  uint32_t firstSeq();                            // the oldest record held; nextSeq() if none
  uint32_t failures() const { return failures_; }
  bool     tornAtBoot() const { return torn_; }

  // Reads forward from a sequence number. A cursor stays usable while records are added:
  // if the ring overwrites its place, it carries on from the oldest record left.
  struct Cursor {
    uint32_t sector;
    uint32_t off;
    uint32_t min_seq;
  };
  Cursor from(uint32_t seq);
  // The next record, or false at the end. `cap` should be kMaxPayload; a longer record is
  // cut to it.
  bool next(Cursor& c, void* out, size_t cap, size_t* len, uint32_t* seq);

 private:
  struct Rec {
    uint32_t seq;
    uint16_t len;
  };
  enum class Read : uint8_t { Ok, End, Bad };

  uint32_t addr(uint32_t sector) const { return base_ + (sector % sectors_) * kSectorBytes; }
  uint32_t oldestSector() const { return head_ >= sectors_ ? head_ - sectors_ + 1 : 1; }
  bool     readHeader(uint32_t index, uint32_t* sector, uint32_t* first_seq);
  bool     sectorValid(uint32_t sector, uint32_t* first_seq);
  // Reads and checks the record at `off`, payload into buf_.
  Read     readRecord(uint32_t sector, uint32_t off, Rec* r);
  bool     openNext();

  FlashRegion& flash_;
  uint32_t     base_;
  uint16_t     sectors_;
  uint8_t      id_;
  bool         ok_       = false;
  bool         torn_     = false;
  uint32_t     head_     = 0;             // 0: nothing written yet
  uint32_t     off_      = kSectorBytes;  // next write in the head; kSectorBytes: closed
  uint32_t     next_seq_ = 1;
  uint32_t     failures_ = 0;
  alignas(4) uint8_t buf_[12 + kMaxPayload];
};

}  // namespace aqualink::storage

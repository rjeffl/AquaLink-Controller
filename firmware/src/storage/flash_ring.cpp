// SPDX-License-Identifier: MIT
//
// A ring of records on raw flash. Task FW-11. Arduino-free.
//
// Sector header, 20 bytes: magic "AQRG" | id u8 | version u8 | sectors u16 | sector u32 |
// first_seq u32 | CRC-32 of the 16 bytes before it. `sectors` is in there so that a later
// change of ring size can't mistake the old layout for its own.
// Record: CRC-32 u32 of everything after it | len u16 | 0x5AA5 u16 | seq u32 | payload |
// 0xFF padding to 4 bytes. Little-endian throughout.

#include "storage/flash_ring.h"

#include <algorithm>
#include <cstring>

#include "storage/nvs_store.h"

namespace aqualink::storage {

namespace {

constexpr uint32_t kMagic      = 0x47525141;  // "AQRG"
constexpr uint8_t  kVersion    = 1;
constexpr uint32_t kHeaderLen  = 20;
constexpr uint32_t kRecLen     = 12;
constexpr uint16_t kRecMark    = 0x5AA5;

void put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
  return p[0] | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
uint32_t padded(uint32_t n) { return (n + 3) & ~3u; }

// Of a record laid out in `rec`: everything after the CRC field, padding left out.
uint32_t record_crc(const uint8_t* rec, size_t len) { return crc32(rec + 4, kRecLen - 4 + len); }

}  // namespace

bool FlashRing::readHeader(uint32_t index, uint32_t* sector, uint32_t* first_seq) {
  uint8_t h[kHeaderLen];
  if (!flash_.read(base_ + index * kSectorBytes, h, sizeof h)) return false;
  if (get32(h) != kMagic || h[4] != id_ || h[5] != kVersion || get16(h + 6) != sectors_ ||
      get32(h + 16) != crc32(h, 16)) {
    return false;
  }
  *sector    = get32(h + 8);
  *first_seq = get32(h + 12);
  return *sector != 0 && *sector % sectors_ == index;
}

bool FlashRing::sectorValid(uint32_t sector, uint32_t* first_seq) {
  uint32_t s = 0;
  return readHeader(sector % sectors_, &s, first_seq) && s == sector;
}

FlashRing::Read FlashRing::readRecord(uint32_t sector, uint32_t off, Rec* r) {
  if (off + kRecLen > kSectorBytes) return Read::End;
  if (!flash_.read(addr(sector) + off, buf_, kRecLen)) return Read::Bad;
  if (std::all_of(buf_, buf_ + kRecLen, [](uint8_t b) { return b == 0xFF; })) return Read::End;
  r->len = get16(buf_ + 4);
  r->seq = get32(buf_ + 8);
  if (get16(buf_ + 6) != kRecMark || r->len == 0 || r->len > kMaxPayload ||
      off + kRecLen + r->len > kSectorBytes) {
    return Read::Bad;
  }
  if (!flash_.read(addr(sector) + off + kRecLen, buf_ + kRecLen, r->len)) return Read::Bad;
  return get32(buf_) == record_crc(buf_, r->len) ? Read::Ok : Read::Bad;
}

bool FlashRing::begin() {
  ok_       = false;
  torn_     = false;
  head_     = 0;
  off_      = kSectorBytes;
  next_seq_ = 1;
  if (sectors_ < 2 || base_ % kSectorBytes != 0 ||
      base_ + sectors_ * kSectorBytes > flash_.size()) {
    return false;
  }
  for (uint32_t i = 0; i < sectors_; ++i) {
    uint32_t s = 0, first = 0;
    if (readHeader(i, &s, &first) && s > head_) {
      head_     = s;
      next_seq_ = first;
    }
  }
  ok_ = true;
  if (head_ == 0) return true;

  uint32_t off = kHeaderLen;
  for (;;) {
    Rec        r{};
    const Read rd = readRecord(head_, off, &r);
    if (rd == Read::Ok) {
      next_seq_ = r.seq + 1;
      off += padded(kRecLen + r.len);
      continue;
    }
    torn_ = rd == Read::Bad;
    break;
  }
  // The rest must be blank before it's written: a torn write can leave a blank header with
  // later bytes programmed.
  for (uint32_t o = off; !torn_ && o < kSectorBytes;) {
    const size_t n = std::min<size_t>(sizeof buf_, kSectorBytes - o);
    if (!flash_.read(addr(head_) + o, buf_, n) ||
        !std::all_of(buf_, buf_ + n, [](uint8_t b) { return b == 0xFF; })) {
      torn_ = true;
    }
    o += n;
  }
  off_ = torn_ ? kSectorBytes : off;
  return true;
}

bool FlashRing::openNext() {
  // A sector that won't erase or take its header is skipped; its stale number never matches.
  for (int tries = 0; tries < 3; ++tries) {
    ++head_;
    uint8_t h[kHeaderLen];
    put32(h, kMagic);
    h[4] = id_;
    h[5] = kVersion;
    put16(h + 6, sectors_);
    put32(h + 8, head_);
    put32(h + 12, next_seq_);
    put32(h + 16, crc32(h, 16));
    if (flash_.erase(addr(head_)) && flash_.write(addr(head_), h, sizeof h)) {
      off_ = kHeaderLen;
      return true;
    }
    ++failures_;
  }
  off_ = kSectorBytes;
  return false;
}

bool FlashRing::append(const void* data, size_t len) {
  if (!ok_ || len == 0 || len > kMaxPayload) return false;
  const uint32_t need = padded(static_cast<uint32_t>(kRecLen + len));
  for (int tries = 0; tries < 2; ++tries) {
    if (off_ + need > kSectorBytes && !openNext()) return false;
    std::memset(buf_, 0xFF, need);
    put16(buf_ + 4, static_cast<uint16_t>(len));
    put16(buf_ + 6, kRecMark);
    put32(buf_ + 8, next_seq_);
    std::memcpy(buf_ + kRecLen, data, len);
    put32(buf_, record_crc(buf_, len));
    if (flash_.write(addr(head_) + off_, buf_, need)) {
      off_ += need;
      ++next_seq_;
      return true;
    }
    ++failures_;
    off_ = kSectorBytes;  // what's there now is unknown: go on in the next sector
  }
  return false;
}

uint32_t FlashRing::firstSeq() {
  if (!ok_ || head_ == 0) return next_seq_;
  Cursor   c = from(0);
  size_t   len = 0;
  uint32_t seq = 0;
  return next(c, nullptr, 0, &len, &seq) ? seq : next_seq_;
}

FlashRing::Cursor FlashRing::from(uint32_t seq) {
  Cursor c{oldestSector(), kHeaderLen, seq};
  if (!ok_ || head_ == 0) return c;
  for (uint32_t s = head_; s >= oldestSector(); --s) {
    uint32_t first = 0;
    if (sectorValid(s, &first) && first <= seq) {
      c.sector = s;
      break;
    }
  }
  return c;
}

bool FlashRing::next(Cursor& c, void* out, size_t cap, size_t* len, uint32_t* seq) {
  if (!ok_ || head_ == 0) return false;
  if (c.sector < oldestSector()) {
    c.sector = oldestSector();
    c.off    = kHeaderLen;
  }
  while (c.sector <= head_) {
    uint32_t first = 0;
    if (c.off != kHeaderLen || sectorValid(c.sector, &first)) {
      for (;;) {
        Rec        r{};
        const Read rd = readRecord(c.sector, c.off, &r);
        if (rd != Read::Ok) break;
        c.off += padded(kRecLen + r.len);
        if (r.seq < c.min_seq) continue;
        c.min_seq = r.seq + 1;
        *len      = std::min<size_t>(r.len, cap);
        *seq      = r.seq;
        if (*len > 0) std::memcpy(out, buf_ + kRecLen, *len);
        return true;
      }
    }
    if (c.sector == head_) return false;  // stay put: more may be added here
    ++c.sector;
    c.off = kHeaderLen;
  }
  return false;
}

}  // namespace aqualink::storage

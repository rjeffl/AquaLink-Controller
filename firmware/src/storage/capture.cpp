// SPDX-License-Identifier: MIT
//
// High-rate capture (FR-DX3). Task FW-17. Arduino-free. The header has the rules and the format.
//
// Page, little-endian: CRC-32 of the rest u32 | capture u32 | page in the capture u16 | type u8 |
// frames in it u8 | magic u32 | 240 bytes. Meta: window s, start unix (low, high), start uptime s, all
// u32. End: end u32, frames u32, dropped u32, duration ms u32. Frames: up to 12 of Rec.

#include "storage/capture.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "log/log.h"
#include "storage/nvs_store.h"

namespace aqualink::capture {

namespace {

constexpr const char* kTag   = "capture";
constexpr uint32_t    kMagic = 0x31504341;  // "ACP1"

// Pages for a window: its frames, one more for a rate a little over 25 Hz, and the first and last.
uint32_t sectors_for(uint32_t window_s) {
  const uint32_t pages = (window_s * kRateHz + Files::kRecsPerPage - 1) / Files::kRecsPerPage + 3;
  return (pages + Files::kSectorPages - 1) / Files::kSectorPages;
}

uint32_t crc_of(const void* page) {
  return storage::crc32(static_cast<const uint8_t*>(page) + 4, Files::kPage - 4);
}

}  // namespace

const char* wire(End e) {
  switch (e) {
    case End::Window:     return "window";
    case End::Stopped:    return "stopped";
    case End::FeatureOff: return "feature_off";
    case End::Restart:    return "restart";
    case End::Full:       return "full";
    case End::FlashError: return "flash_error";
    case End::Cut:        return "cut";
    case End::None:       break;
  }
  return "running";
}

// --- pipe -------------------------------------------------------------------------------

void Pipe::open(const Meta& m) {
  meta_    = m;
  end_     = End::None;
  dropped_ = 0;
  failed_.store(End::None, std::memory_order_relaxed);
  state_.store(State::Recording, std::memory_order_release);
}

bool Pipe::push(const Rec& r) {
  const uint32_t h = head_.load(std::memory_order_relaxed);
  if (h - tail_.load(std::memory_order_acquire) == kPipeFrames) return false;
  buf_[h % kPipeFrames] = r;
  head_.store(h + 1, std::memory_order_release);
  return true;
}

void Pipe::close(End why, uint32_t dropped) {
  end_     = why;
  dropped_ = dropped;
  state_.store(State::Ending, std::memory_order_release);
}

bool Pipe::pop(Rec* r) {
  const uint32_t t = tail_.load(std::memory_order_relaxed);
  if (t == head_.load(std::memory_order_acquire)) return false;
  *r = buf_[t % kPipeFrames];
  tail_.store(t + 1, std::memory_order_release);
  return true;
}

size_t Pipe::waiting() const {
  return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_relaxed);
}

void Pipe::space(uint32_t room_s, uint32_t next_id) {
  room_s_.store(room_s, std::memory_order_relaxed);
  next_id_.store(next_id, std::memory_order_relaxed);
}

// --- recorder ---------------------------------------------------------------------------

Refused Recorder::start(uint32_t window_s, bool measuring, clock::Now now) {
  if (!measuring) return Refused::Disabled;
  if (!pipe_.idle()) return Refused::Busy;
  if (window_s > pipe_.roomS()) return Refused::Full;
  view_          = View{};
  view_.running  = true;
  view_.id       = pipe_.nextId();
  view_.window_s = window_s;
  timed_         = false;
  pipe_.open(Meta{window_s, now.unix_s, now.mono_s});
  LOG_I(kTag, "started id=%u window_s=%u", static_cast<unsigned>(view_.id),
        static_cast<unsigned>(window_s));
  return Refused::No;
}

bool Recorder::end(End why) {
  if (!view_.running) return false;
  view_.running = false;
  view_.end     = why;
  pipe_.close(why, view_.dropped);
  LOG_I(kTag, "ended id=%u why=%s frames=%u dropped=%u", static_cast<unsigned>(view_.id), wire(why),
        static_cast<unsigned>(view_.frames), static_cast<unsigned>(view_.dropped));
  return true;
}

uint32_t Recorder::since(uint32_t t_ms) {
  if (!timed_) {
    timed_    = true;
    start_ms_ = t_ms;
  }
  const int32_t d = static_cast<int32_t>(t_ms - start_ms_);
  return d < 0 ? 0 : static_cast<uint32_t>(d);  // a frame that waited while a tick set the start
}

void Recorder::sample(const analog::Frame& f) {
  if (!view_.running) return;
  const uint32_t t = since(f.t_ms);
  if (t >= view_.window_s * 1000) {
    end(End::Window);
    return;
  }
  Rec r;
  r.t_fresh = t << 8 | f.fresh;
  std::memcpy(r.mv, f.mv, sizeof r.mv);
  if (pipe_.push(r)) {
    ++view_.frames;
  } else {
    ++view_.dropped;
  }
}

void Recorder::tick(uint32_t t_ms, clock::Now) {
  if (!view_.running) return;
  const End failed = pipe_.failed();
  if (failed != End::None) {
    end(failed);
  } else if (since(t_ms) >= view_.window_s * 1000) {
    end(End::Window);  // with the Waveshare silent too
  }
}

bool show(const View& v, size_t i, char* out, size_t cap) {
  if (i > 0) return false;
  if (v.id == 0) {
    std::snprintf(out, cap, "capture: none since boot");
  } else {
    std::snprintf(out, cap, "capture id=%u state=%s window_s=%u frames=%u dropped=%u",
                  static_cast<unsigned>(v.id), wire(v.end), static_cast<unsigned>(v.window_s),
                  static_cast<unsigned>(v.frames), static_cast<unsigned>(v.dropped));
  }
  return true;
}

void format(const Info& c, char* out, size_t cap) {
  char ts[24];
  if (!clock::iso8601(c.meta.start_unix, ts, sizeof ts)) std::snprintf(ts, sizeof ts, "unknown");
  std::snprintf(out, cap, "%u start=%s window_s=%u s=%.1f frames=%u dropped=%u end=%s",
                static_cast<unsigned>(c.id), ts, static_cast<unsigned>(c.meta.window_s),
                c.dur_ms / 1000.0, static_cast<unsigned>(c.frames),
                static_cast<unsigned>(c.dropped), wire(c.end));
}

// --- files: finding ---------------------------------------------------------------------

bool Files::load(uint32_t sector, uint32_t page, Page* p) {
  return flash_.read(addr(sector, page), p, kPage) && p->magic == kMagic && p->crc == crc_of(p) &&
         p->count <= kRecsPerPage;
}

bool Files::begin(Pipe& p) {
  ok_ = flash_.size() > base_ && sectors() >= sectors_for(kWindowMinS);
  n_  = 0;
  if (ok_) {
    for (uint32_t s = 0; s < sectors(); ++s) {
      if (!load(s, 0, &in_)) continue;
      next_id_ = std::max(next_id_, in_.id + 1);  // over the remains of deleted ones too
      if (in_.index == 0 && in_.type == Type::Meta && n_ < kMaxCaptures) scan(s);
    }
    std::sort(list_, list_ + n_, [](const Info& a, const Info& b) { return a.id < b.id; });
  }
  publish(p);
  return ok_;
}

// The capture whose first page is in in_.
void Files::scan(uint32_t first) {
  Info& c           = list_[n_++];
  c                 = Info{};
  c.id              = in_.id;
  c.first           = static_cast<uint16_t>(first);
  c.meta.window_s   = in_.words[0];
  c.meta.start_unix = static_cast<int64_t>(static_cast<uint64_t>(in_.words[2]) << 32 | in_.words[1]);
  c.meta.start_mono = in_.words[3];
  c.end             = End::Cut;
  uint32_t s        = 1;
  while (first + s < sectors() && load(first + s, 0, &in_) && in_.id == c.id &&
         in_.index == s * kSectorPages) {
    ++s;
  }
  c.sectors = static_cast<uint16_t>(s);
  // Its last sound page is in the last sector. Every page of frames before it is full.
  for (uint32_t i = kSectorPages; i-- > 0;) {
    const uint32_t index = (s - 1) * kSectorPages + i;
    if (index == 0) break;
    if (!load(first + s - 1, i, &in_) || in_.id != c.id || in_.index != index) continue;
    if (in_.type == Type::End) {
      c.end     = static_cast<End>(in_.words[0]);
      c.frames  = in_.words[1];
      c.dropped = in_.words[2];
      c.dur_ms  = in_.words[3];
      c.pages   = static_cast<uint16_t>(index - 1);
    } else {
      c.pages  = static_cast<uint16_t>(index);
      c.frames = (index - 1) * kRecsPerPage + in_.count;
      if (in_.count > 0) c.dur_ms = in_.recs[in_.count - 1].t_fresh >> 8;
    }
    break;
  }
}

uint32_t Files::gap(uint32_t need, uint32_t* at) const {
  uint32_t best = 0, from = 0;
  while (from < sectors()) {
    // The next capture at or after `from`.
    uint32_t to = sectors(), after = sectors();
    for (size_t i = 0; i < n_; ++i) {
      if (list_[i].first >= from && list_[i].first < to) {
        to    = list_[i].first;
        after = to + std::max<uint32_t>(1, list_[i].sectors);
      }
    }
    if (to - from > best) {
      best = to - from;
      *at  = from;
      if (best >= need) return best;
    }
    from = after;
  }
  return best;
}

uint32_t Files::roomS() const {
  if (!ok_ || n_ == kMaxCaptures) return 0;
  uint32_t       at    = 0;
  const uint32_t pages = gap(UINT32_MAX, &at) * kSectorPages;
  return pages < 4 ? 0 : std::min<uint32_t>((pages - 3) * kRecsPerPage / kRateHz, kWindowMaxS);
}

Info* Files::find(uint32_t id) {
  for (size_t i = 0; i < n_; ++i) {
    if (list_[i].id == id) return &list_[i];
  }
  return nullptr;
}

// --- files: saving ----------------------------------------------------------------------

bool Files::put(Type t) {
  const Info& c = list_[n_ - 1];
  out_.id       = c.id;
  out_.index    = static_cast<uint16_t>(page_);
  out_.type     = t;
  out_.magic    = kMagic;
  out_.crc      = crc_of(&out_);
  const bool ok = flash_.write(addr(c.first + page_ / kSectorPages, page_ % kSectorPages), &out_, kPage);
  ++page_;  // a failed page is spoiled: never written twice
  erased_ = erased_ && page_ % kSectorPages != 0;
  out_    = Page{};
  return ok;
}

void Files::broken(Pipe& p, End why) {
  bad_ = true;
  why_ = why;
  p.fail(why);
  LOG_E(kTag, "id=%u stopped saving: %s", static_cast<unsigned>(list_[n_ - 1].id), wire(why));
}

void Files::openFile(Pipe& p) {
  const Meta     m    = p.meta();
  const uint32_t need = sectors_for(m.window_s);
  uint32_t       at   = 0;
  const bool     fits = gap(need, &at) >= need;  // before it's in the list itself
  writing_ = true;
  bad_ = erased_ = false;
  page_          = 0;
  reserved_      = need;
  Info& c        = list_[n_++];
  c              = Info{};
  c.id           = next_id_++;
  c.meta         = m;
  if (!fits) {  // Recorder::start() has checked
    reserved_ = 0;
    broken(p, End::Full);
  }
  c.first       = static_cast<uint16_t>(at);
  c.sectors     = static_cast<uint16_t>(reserved_);
  out_          = Page{};
  out_.words[0] = m.window_s;
  out_.words[1] = static_cast<uint32_t>(m.start_unix);
  out_.words[2] = static_cast<uint32_t>(static_cast<uint64_t>(m.start_unix) >> 32);
  out_.words[3] = m.start_mono;
}

void Files::closeFile(Pipe& p) {
  Info& c   = list_[n_ - 1];
  c.end     = bad_ ? why_ : p.end();
  c.dropped = p.dropped();
  // After a failed write there may still be room for the end in this sector.
  if (page_ > 0 && erased_) {
    out_          = Page{};
    out_.words[0] = static_cast<uint32_t>(c.end);
    out_.words[1] = c.frames;
    out_.words[2] = c.dropped;
    out_.words[3] = c.dur_ms;
    if (!put(Type::End)) LOG_E(kTag, "id=%u end not saved", static_cast<unsigned>(c.id));
  }
  c.sectors = static_cast<uint16_t>((page_ + kSectorPages - 1) / kSectorPages);
  LOG_I(kTag, "saved id=%u frames=%u end=%s", static_cast<unsigned>(c.id),
        static_cast<unsigned>(c.frames), wire(c.end));
  if (page_ <= 1 && bad_) --n_;  // not even its first page
  writing_ = false;
  publish(p);
  p.finish();
}

void Files::service(Pipe& p, bool allow_flash) {
  if (!ok_ || !p.active() || !allow_flash) return;
  if (!writing_) openFile(p);
  for (size_t i = 0; i < kPagesPerPass; ++i) {
    Rec r;
    if (bad_) {
      while (p.pop(&r)) {}
      if (p.ending()) closeFile(p);
      return;
    }
    // Read before the pipe: once it's true no frame can follow.
    const bool ending = p.ending();
    if (page_ > 0) {
      while (out_.count < kRecsPerPage && p.pop(&r)) out_.recs[out_.count++] = r;
      if (out_.count < kRecsPerPage && !ending) return;
    }
    if (!erased_) {
      const uint32_t s = page_ / kSectorPages;
      if (!flash_.erase(addr(list_[n_ - 1].first + s, 0))) {
        broken(p, End::FlashError);
        continue;
      }
      erased_ = true;
      return;  // the page goes out on the next pass
    }
    Info& c = list_[n_ - 1];
    if (page_ == 0) {
      if (!put(Type::Meta)) broken(p, End::FlashError);
    } else if (out_.count == 0) {
      closeFile(p);
      return;
    } else if (page_ + 1 >= reserved_ * kSectorPages) {
      broken(p, End::Full);  // the last page is the end's
    } else {
      const uint32_t n = out_.count, last = out_.recs[n - 1].t_fresh >> 8;
      if (!put(Type::Frames)) {
        broken(p, End::FlashError);
        continue;
      }
      c.pages = static_cast<uint16_t>(page_ - 1);
      c.frames += n;
      c.dur_ms = last;
    }
  }
}

Files::Del Files::remove(uint32_t id, Pipe& p) {
  Info* c = find(id);
  if (c == nullptr) return Del::NotFound;
  if (id == read_id_ || (writing_ && c == &list_[n_ - 1])) return Del::Busy;
  if (!flash_.erase(addr(c->first, 0))) return Del::Failed;
  std::copy(c + 1, list_ + n_, c);
  --n_;
  publish(p);
  return Del::Ok;
}

// --- files: reading ---------------------------------------------------------------------

bool Files::startRead(uint32_t id) {
  const Info* c = find(id);
  if (c == nullptr || (writing_ && c == &list_[n_ - 1])) return false;
  read_id_ = id;
  r_page_ = r_rec_ = r_rows_ = r_bad_ = 0;
  r_loaded_ = false;
  return true;
}

bool Files::nextChunk(char* out, size_t cap, size_t* len) {
  constexpr size_t kLineMax = 72;  // a frame's longest is 65
  const Info*      c        = find(read_id_);
  size_t           n        = 0;
  *len                      = 0;
  out[0]                    = '\0';
  if (read_id_ == 0 || c == nullptr) return false;
  if (r_page_ == 0) {
    char m[120];
    format(*c, m, sizeof m);
    n       = static_cast<size_t>(std::snprintf(out, cap, "#capture %s\n", m));
    n       = std::min(n, cap - 1);
    r_page_ = 1;
    *len    = n;
    return true;
  }
  if (r_page_ == 1 && !r_loaded_ && r_bad_ == 0) {
    n = static_cast<size_t>(std::snprintf(out, cap, "t_ms,fresh,ai1,ai2,ai3,ai4,ai5,ai6,ai7,ai8\n"));
  }
  while (n + kLineMax < cap) {
    if (r_page_ > c->pages) {
      n += static_cast<size_t>(std::snprintf(out + n, cap - n, "#end rows=%u bad_pages=%u\n",
                                             static_cast<unsigned>(r_rows_),
                                             static_cast<unsigned>(r_bad_)));
      read_id_ = 0;
      break;
    }
    if (!r_loaded_) {
      r_rec_ = 0;
      if (!load(c->first + r_page_ / kSectorPages, r_page_ % kSectorPages, &in_) ||
          in_.id != c->id || in_.index != r_page_ || in_.type != Type::Frames) {
        ++r_bad_;
        ++r_page_;
        continue;
      }
      r_loaded_ = true;
    }
    if (r_rec_ == in_.count) {
      ++r_page_;
      r_loaded_ = false;
      continue;
    }
    const Rec& r = in_.recs[r_rec_++];
    n += static_cast<size_t>(std::snprintf(
        out + n, cap - n, "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", static_cast<unsigned>(r.t_fresh >> 8),
        static_cast<unsigned>(r.t_fresh & 0xFF), r.mv[0], r.mv[1], r.mv[2], r.mv[3], r.mv[4], r.mv[5],
        r.mv[6], r.mv[7]));
    ++r_rows_;
  }
  *len = n;
  return true;
}

}  // namespace aqualink::capture

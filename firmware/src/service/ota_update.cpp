// SPDX-License-Identifier: MIT
//
// Signed OTA upload (FR-C5). Task FW-19. Arduino-free.

#include "service/ota_update.h"

#include <cstring>

namespace aqualink::ota {

namespace {

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

bool parse_sig(const char* hex, uint8_t (&out)[kSigLen]) {
  if (hex == nullptr || std::strlen(hex) != 2 * kSigLen) return false;
  uint8_t tmp[kSigLen];
  for (size_t i = 0; i < kSigLen; ++i) {
    const int hi = hex_digit(hex[2 * i]);
    const int lo = hex_digit(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    tmp[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  std::memcpy(out, tmp, kSigLen);
  return true;
}

bool Receiver::begin(uint32_t size, const uint8_t (&sig)[kSigLen], uint32_t now_ms) {
  if (state_ == State::Receiving) {
    reason_ = "upload in progress";
    return false;
  }
  state_ = State::Idle;
  if (!verifier_.hasKey()) {
    reason_ = "no signing key in this build";
    return false;
  }
  if (size < kMinImageSize || size > slot_.capacity()) {
    reason_ = "bad size";
    return false;
  }
  if (!slot_.begin(size)) {
    reason_ = "slot begin failed";
    return false;
  }
  std::memcpy(sig_, sig, kSigLen);
  hash_.reset();
  size_     = size;
  received_ = 0;
  last_ms_  = now_ms;
  reason_   = "";
  state_    = State::Receiving;
  return true;
}

size_t Receiver::feed(const uint8_t* p, size_t n, uint32_t now_ms) {
  if (state_ != State::Receiving || n == 0) return 0;
  const uint32_t left = size_ - received_;
  const size_t   take = n < left ? n : left;
  if (!slot_.write(p, take)) {
    fail("flash write failed");
    return take;
  }
  hash_.update(p, take);
  received_ += static_cast<uint32_t>(take);
  last_ms_ = now_ms;
  if (received_ < size_) return take;

  uint8_t h[kHashLen];
  hash_.final(h);
  if (!verifier_.verify(h, sig_)) {
    fail("bad signature");
    return take;
  }
  if (!slot_.commit()) {
    fail("image check failed");
    return take;
  }
  state_ = State::Done;
  return take;
}

void Receiver::poll(uint32_t now_ms) {
  if (state_ == State::Receiving && now_ms - last_ms_ >= kStallMs) fail("stalled");
}

void Receiver::cancel(const char* reason) {
  if (state_ == State::Receiving) fail(reason);
}

void Receiver::reset() {
  if (state_ != State::Receiving) state_ = State::Idle;
}

void Receiver::fail(const char* reason) {
  slot_.abort();
  reason_ = reason;
  state_  = State::Failed;
}

}  // namespace aqualink::ota

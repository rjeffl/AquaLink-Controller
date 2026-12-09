// SPDX-License-Identifier: MIT
//
// Signed OTA upload: receive, hash, verify, then switch slots (FR-C5, D11). Task FW-19.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). The flash slot, the hash and the
// signature check sit behind interfaces; service/ota_esp supplies the device versions.
//
// The upload arrives on an authenticated console session (service/console):
//   ota begin <size> <signature hex> confirm
// then exactly <size> bytes of firmware.bin. The signature is ECDSA P-256 over the
// image's SHA-256, as 64 bytes r||s, made by scripts/ota_upload.py with the key that
// scripts/ota_keygen.py made. The slot switches only after the whole image has arrived
// and the signature checks out; anything else leaves the running image to boot next.
//
// A build with no public key (service/ota_pubkey.h unset) refuses every upload.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aqualink::ota {

inline constexpr size_t   kSigLen       = 64;  // r || s, big-endian
inline constexpr size_t   kHashLen      = 32;  // SHA-256
inline constexpr uint32_t kStallMs      = 30000;
inline constexpr uint32_t kMinImageSize = 64 * 1024;  // anything smaller isn't an image

// The inactive app slot.
class Slot {
 public:
  virtual ~Slot() = default;
  virtual uint32_t capacity() const = 0;
  // Opens the inactive slot for `size` bytes, erasing what it needs.
  virtual bool begin(uint32_t size) = 0;
  virtual bool write(const uint8_t* p, size_t n) = 0;
  // Checks the image's own format, then makes it boot next, on trial.
  virtual bool commit() = 0;
  // Abandons the upload; the running image stays next.
  virtual void abort() = 0;
};

class Hash {
 public:
  virtual ~Hash() = default;
  virtual void reset() = 0;
  virtual void update(const uint8_t* p, size_t n) = 0;
  virtual void final(uint8_t (&out)[kHashLen]) = 0;
};

class Verifier {
 public:
  virtual ~Verifier() = default;
  virtual bool hasKey() const = 0;
  virtual bool verify(const uint8_t (&hash)[kHashLen], const uint8_t (&sig)[kSigLen]) = 0;
};

enum class State : uint8_t { Idle, Receiving, Done, Failed };

// Parses 128 hex digits into a signature. False on anything else.
bool parse_sig(const char* hex, uint8_t (&out)[kSigLen]);

class Receiver {
 public:
  Receiver(Slot& slot, Hash& hash, Verifier& verifier)
      : slot_(slot), hash_(hash), verifier_(verifier) {}

  // Starts an upload. False, with reason(), if it can't: no key, a bad size, the slot.
  bool begin(uint32_t size, const uint8_t (&sig)[kSigLen], uint32_t now_ms);

  // Takes up to the bytes still expected and returns how many it took. When the last
  // byte arrives it verifies and commits: state() is then Done or Failed.
  size_t feed(const uint8_t* p, size_t n, uint32_t now_ms);

  // Fails an upload that has stalled for kStallMs. Call each pass.
  void poll(uint32_t now_ms);
  // Abandons an upload in progress (the session closed).
  void cancel(const char* reason);
  // Back to Idle after Done or Failed has been reported.
  void reset();

  State       state() const { return state_; }
  uint32_t    received() const { return received_; }
  uint32_t    size() const { return size_; }
  const char* reason() const { return reason_; }

 private:
  void fail(const char* reason);

  Slot&     slot_;
  Hash&     hash_;
  Verifier& verifier_;
  State     state_    = State::Idle;
  uint32_t  size_     = 0;
  uint32_t  received_ = 0;
  uint32_t  last_ms_  = 0;
  uint8_t   sig_[kSigLen] = {};
  const char* reason_ = "";
};

}  // namespace aqualink::ota

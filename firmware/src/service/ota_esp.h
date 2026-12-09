// SPDX-License-Identifier: MIT
//
// The device side of OTA (FR-C5, D11): the inactive app slot, SHA-256 and ECDSA P-256
// through mbedTLS, and the trial-boot calls. Task FW-19. ESP-IDF only.
//
// Rollback relies on the bootloader's CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE, which the
// Arduino core's prebuilt bootloader sets (sdkconfig of framework-arduinoespressif32
// 3.20014). FW-19's bench check confirms it. This file defines verifyRollbackLater(), so
// the core leaves a new image pending for the logic task to mark good or roll back.

#pragma once

#include <cstdint>

#include "service/ota_update.h"

namespace aqualink::ota {

class EspSlot : public Slot {
 public:
  uint32_t capacity() const override;
  bool     begin(uint32_t size) override;
  bool     write(const uint8_t* p, size_t n) override;
  bool     commit() override;
  void     abort() override;

 private:
  uint32_t handle_ = 0;
  bool     open_   = false;
};

class EspSha256 : public Hash {
 public:
  EspSha256();
  ~EspSha256() override;
  void reset() override;
  void update(const uint8_t* p, size_t n) override;
  void final(uint8_t (&out)[kHashLen]) override;

 private:
  alignas(8) uint8_t ctx_[256];  // mbedtls_sha256_context, kept out of this header
};

// Checks against ota_pubkey.h.
class EspVerifier : public Verifier {
 public:
  bool hasKey() const override;
  bool verify(const uint8_t (&hash)[kHashLen], const uint8_t (&sig)[kSigLen]) override;
};

// The running image is on trial (bootloader state pending-verify).
bool        running_pending();
// "ota_0" or "ota_1".
const char* running_label();
void        mark_good();
// Marks this image bad and reboots into the last good one. Doesn't return.
[[noreturn]] void roll_back();

}  // namespace aqualink::ota

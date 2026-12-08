// SPDX-License-Identifier: MIT
//
// OTA on the device (FR-C5). Task FW-19.

#include "service/ota_esp.h"

#include <esp_ota_ops.h>
#include <esp_system.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/sha256.h>

#include <cstring>

#include "service/ota_pubkey.h"

// The core marks a pending image good in initArduino() unless this says not to. The logic
// task decides instead (service/trial_boot).
extern "C" bool verifyRollbackLater() { return true; }

namespace aqualink::ota {

static_assert(sizeof(mbedtls_sha256_context) <= 256, "EspSha256::ctx_ too small");

namespace {
mbedtls_sha256_context* ctx(uint8_t* p) { return reinterpret_cast<mbedtls_sha256_context*>(p); }
}  // namespace

uint32_t EspSlot::capacity() const {
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  return p == nullptr ? 0 : p->size;
}

bool EspSlot::begin(uint32_t size) {
  abort();
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  if (p == nullptr) return false;
  esp_ota_handle_t h = 0;
  if (esp_ota_begin(p, size, &h) != ESP_OK) return false;  // erases what `size` needs
  handle_ = h;
  open_   = true;
  return true;
}

bool EspSlot::write(const uint8_t* p, size_t n) {
  return open_ && esp_ota_write(handle_, p, n) == ESP_OK;
}

bool EspSlot::commit() {
  if (!open_) return false;
  open_ = false;
  // esp_ota_end checks the image header, segments and its appended SHA-256.
  if (esp_ota_end(handle_) != ESP_OK) return false;
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  return p != nullptr && esp_ota_set_boot_partition(p) == ESP_OK;
}

void EspSlot::abort() {
  if (open_) esp_ota_abort(handle_);
  open_ = false;
}

EspSha256::EspSha256() { mbedtls_sha256_init(ctx(ctx_)); }
EspSha256::~EspSha256() { mbedtls_sha256_free(ctx(ctx_)); }
void EspSha256::reset() { mbedtls_sha256_starts_ret(ctx(ctx_), 0); }
void EspSha256::update(const uint8_t* p, size_t n) { mbedtls_sha256_update_ret(ctx(ctx_), p, n); }
void EspSha256::final(uint8_t (&out)[kHashLen]) { mbedtls_sha256_finish_ret(ctx(ctx_), out); }

bool EspVerifier::hasKey() const { return kHasPubKey; }

bool EspVerifier::verify(const uint8_t (&hash)[kHashLen], const uint8_t (&sig)[kSigLen]) {
  if (!kHasPubKey) return false;
  mbedtls_ecp_group grp;
  mbedtls_ecp_point q;
  mbedtls_mpi       r, s;
  mbedtls_ecp_group_init(&grp);
  mbedtls_ecp_point_init(&q);
  mbedtls_mpi_init(&r);
  mbedtls_mpi_init(&s);
  const bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
                  mbedtls_ecp_point_read_binary(&grp, &q, kPubKey, sizeof kPubKey) == 0 &&
                  mbedtls_ecp_check_pubkey(&grp, &q) == 0 &&
                  mbedtls_mpi_read_binary(&r, sig, 32) == 0 &&
                  mbedtls_mpi_read_binary(&s, sig + 32, 32) == 0 &&
                  mbedtls_ecdsa_verify(&grp, hash, kHashLen, &q, &r, &s) == 0;
  mbedtls_mpi_free(&s);
  mbedtls_mpi_free(&r);
  mbedtls_ecp_point_free(&q);
  mbedtls_ecp_group_free(&grp);
  return ok;
}

bool running_pending() {
  esp_ota_img_states_t st;
  const esp_partition_t* p = esp_ota_get_running_partition();
  return p != nullptr && esp_ota_get_state_partition(p, &st) == ESP_OK &&
         st == ESP_OTA_IMG_PENDING_VERIFY;
}

const char* running_label() {
  const esp_partition_t* p = esp_ota_get_running_partition();
  return p == nullptr ? "unknown" : p->label;
}

void mark_good() { esp_ota_mark_app_valid_cancel_rollback(); }

void roll_back() {
  esp_ota_mark_app_invalid_rollback_and_reboot();
  esp_restart();  // only if there was nothing to roll back to
}

}  // namespace aqualink::ota

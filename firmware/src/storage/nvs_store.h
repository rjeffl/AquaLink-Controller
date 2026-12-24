// SPDX-License-Identifier: MIT
//
// Config, calibration and latched-fault persistence (FR-C1, FR-C2, FR-UV7). Task FW-02.
//
// ARDUINO-FREE: builds under env:native. All flash access goes through Backend; the device
// uses storage/nvs_backend_esp (NVS through Preferences), and tests use a fake.
//
// Two records:
// - **"cfg"**: the configuration as tagged records under a schema number. Throttled: the
//   `store` task calls service(), which commits once changes settle, at most once a minute
//   (flash wear). flush() commits now, before an OTA reboot.
// - **"latch"**: the safety latches the interlock owns (FR-UV7). Written through on every
//   change, never throttled. A write that failed is owed: unsaved() says so, and the
//   controller calls save() until one succeeds (FW-31). A latch record that can't be read back sets every latch:
//   a lost latch would reopen the valve after a fault, so the store fails closed. After a read
//   error (FW-32) that is owed to flash too: the record there may be sound and hold less, and a
//   fault that comes now is already set, so nothing else would write it.

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"

namespace aqualink::storage {

class Backend {
 public:
  virtual ~Backend() = default;
  // What read() puts in *len when it can't tell whether there's a record, or what's in it.
  // Not 0, so a caller that only looks for "absent" takes the record as there and unreadable.
  static constexpr size_t kReadError = SIZE_MAX;
  // Reads the record into buf, and its size into *len. False with *len 0 only if there's certainly no
  // record, with *len above cap if it's too large, and with kReadError on any other failure.
  virtual bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) = 0;
  // Writes and commits the whole record. False on any failure.
  virtual bool write(const char* key, const uint8_t* data, size_t len) = 0;
  virtual bool erase(const char* key) = 0;
};

uint32_t crc32(const uint8_t* data, size_t len);

// ---------------------------------------------------------------------------------------
// Config record
// ---------------------------------------------------------------------------------------

inline constexpr size_t kMaxStoreId = 64;  // tunable store IDs are 1–63

// Tunable values by store ID, as read from flash, for migration steps to rewrite.
struct RawTunables {
  bool   present[kMaxStoreId];
  double value[kMaxStoreId];
};

// Turns a schema `from` record into schema `from + 1`. Steps run in order. A key added in
// the new schema needs no step: a missing record takes its default.
struct Migration {
  uint16_t from;
  void (*step)(RawTunables& raw);
};

enum class LoadStatus : uint8_t {
  FirstBoot,  // nothing stored: defaults, no warning
  Loaded,     // current schema
  Migrated,   // older schema, migrated forward
  Reset,      // unreadable, newer than this firmware, or no migration path: defaults
  ReadError,  // flash gave an error, so the record may be sound: defaults, and it's left alone
};
const char* wire(LoadStatus s);

struct LoadReport {
  LoadStatus status;
  uint16_t   stored_schema;  // 0 if none or unreadable
  size_t     defaulted;      // settings that failed their check and took the default
  // Raise `config_reset` (contract §5.4) with `reason`: a reset, or any setting defaulted.
  bool       warn;
  char       reason[64];
};

// Every setting at its longest takes 1097 bytes (test_largest_config_fits).
inline constexpr size_t kMaxConfigBlob = 1536;

// Encodes the persisted settings under config::kSchema. Returns bytes written, 0 if cap
// is too small.
size_t encode_config(const config::Config& cfg, uint8_t* out, size_t cap);

// Decodes into cfg, which is reset to defaults first. Never fails: what it can't use
// takes the default, and the report says so. `current` is the schema to migrate to; only
// tests pass anything but config::kSchema.
LoadReport decode_config(const uint8_t* data, size_t len, config::Config& cfg,
                         const Migration* steps, size_t n_steps,
                         uint16_t current = config::kSchema);

// The firmware's migration table. Empty at schema 1.
extern const Migration* const kMigrations;
extern const size_t           kMigrationCount;

class ConfigStore {
 public:
  static constexpr const char* kKey          = "cfg";
  static constexpr uint32_t    kSettleMs     = 5000;    // quiet time after the last change
  static constexpr uint32_t    kMinIntervalMs = 60000;  // between commits
  static constexpr uint32_t    kMaxDelayMs   = 300000;  // commit even if changes continue

  ConfigStore(Backend& backend, config::Config& cfg, const Migration* steps = kMigrations,
              size_t n_steps = kMigrationCount);

  // Reads "cfg" into the config. After a migration, reset or defaulted setting the record
  // is left dirty, so it's rewritten in the current schema. After a read error it isn't: the next
  // boot may read it. A setting changed before then does replace it.
  LoadReport load(uint32_t mono_ms);
  // What's in force now needs no commit. For start-up's own changes after a read error.
  void       leaveStored();

  // Commits when due. Call from the `store` task, and more often is harmless.
  void service(uint32_t mono_ms);
  // Commits now if anything changed. True if nothing was pending or the write succeeded.
  bool flush(uint32_t mono_ms);

  bool     dirty() const { return cfg_.revision() != saved_rev_; }
  uint32_t commits() const { return commits_; }
  uint32_t failures() const { return failures_; }

 private:
  bool commit(uint32_t mono_ms);

  Backend&         be_;
  config::Config&  cfg_;
  const Migration* steps_;
  size_t           n_steps_;
  uint32_t         saved_rev_;
  uint32_t         seen_rev_;
  uint32_t         first_dirty_ms_ = 0;
  uint32_t         last_change_ms_ = 0;
  uint32_t         last_commit_ms_ = 0;
  bool             committed_once_ = false;
  bool             pending_        = false;
  uint32_t         commits_        = 0;
  uint32_t         failures_       = 0;
};

// ---------------------------------------------------------------------------------------
// Latch record (FR-UV7)
// ---------------------------------------------------------------------------------------

inline constexpr size_t kLatchCount = 5;  // the safety alerts of contract §5.4

// The safety alerts in the latch record's order. Append only: the record stores a bit for each.
inline constexpr alerts::AlertId kLatchAlerts[kLatchCount] = {
    alerts::AlertId::UvFault, alerts::AlertId::UvSenseFault, alerts::AlertId::ValveCircuitFault,
    alerts::AlertId::ValveBranchFault, alerts::AlertId::InterlockFault};

// Index of a safety alert in the latch record. False for an info alert.
bool latch_index(alerts::AlertId id, size_t* out);

enum class LatchLoad : uint8_t {
  Empty,    // no record: nothing latched
  Loaded,
  Corrupt,  // unreadable, or a read error: every latch set, raised time unknown
};

class LatchStore {
 public:
  static constexpr const char* kKey = "latch";

  explicit LatchStore(Backend& backend) : be_(backend) {}

  LatchLoad load();

  // Latches and writes through. A latch already set keeps its first raised time. Returns
  // whether flash has it; the latch holds in RAM either way.
  bool set(alerts::AlertId id, int64_t raised_unix_s);
  // The interlock calls this after a panel clear only (FR-UI3). Writes through.
  bool clear(alerts::AlertId id);

  // The last write failed, so flash may differ from RAM. save() writes RAM's state again, and
  // never changes a latch. True if nothing is owed any more.
  bool unsaved() const { return unsaved_; }
  bool save() { return !unsaved_ || write(); }
  // A latch has been set since the last good write: a power cut could lose it. If the same fault was
  // cleared and that clear is owed too, flash still has the older one.
  bool latchUnsaved() const { return owed_mask_ != 0; }

  bool    isSet(alerts::AlertId id) const;
  int64_t raisedUnix(alerts::AlertId id) const;  // 0 if unknown or not set
  bool    any() const { return mask_ != 0; }
  uint32_t writeFailures() const { return write_failures_; }

 private:
  bool write();

  Backend& be_;
  uint8_t  mask_ = 0;
  uint8_t  owed_mask_  = 0;  // latches set since the last good write
  bool     unsaved_    = false;
  int64_t  raised_[kLatchCount] = {};
  uint32_t write_failures_      = 0;
};

}  // namespace aqualink::storage

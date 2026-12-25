// SPDX-License-Identifier: MIT
//
// Runtime configuration with compile-time defaults (FR-C1, FR-C2; contract §4.0, §4.6).
// Task FW-02.
//
// ARDUINO-FREE: builds under env:native (FR-DX4). storage/nvs_store persists it.
//
// Two kinds of setting:
// - **Tunables**: the contract §4.6 keys. Settable over `cmd/config` within the frozen v1
//   ranges, all-or-nothing per message (FR-A5). No range lets a key disable a latch, a
//   debounce, the interlock or the panel-only clear.
// - **Operating settings** (D40): `control_mode`, the FR-A8 reset settings, the feature settings
//   (FR-C8), the spare I/O enables (FR-A9, FR-DI4) and the per-alert log-only settings. Set one at
//   a time with `cmd/setting` (contract §4.6a), or from the console.
// - **Local settings**: `device_id`, the Droplet's topic prefix, calibration (the CT gain
//   included) and credentials. Set only from the service console
//   (FR-C1, FR-DX6).
// No key in the tunable table reaches the last two.

#pragma once

#include <cstddef>
#include <cstdint>

#include "logic/alerts.h"

namespace aqualink::config {

// Bump when the persisted set of keys or the meaning of one changes, and add a migration
// step in storage/nvs_store.cpp. `cmd/config` must carry this number (contract §4.6).
inline constexpr uint16_t kSchema = 1;

// Contract §4.6, in its order. Values index static tables; append, never reorder.
enum class Key : uint8_t {
  UvWarmupTimeoutS, UvMinOnS, UvMinOffS, UvSenseSettleS, LampWarnD, LampAlarmD,
  ValveDwellS, ValveFaultDebounceS, AwayStaleS,
  PWindowS, PDeadbandPsi, PAutozeroDwellS, PAutozeroStaleDwellS, PAutozeroN,
  LpWarnPsi, LpAlarmPsi, LpTripDebounceS, DiagRaw,
  FlowDeadbandGpm, QualifyMinGpm, PumpOnA, PumpOffA, PumpStartWindowS, SurgeEndRatio,
  PumpStartMargin, ShortCyclePerH, ShortCycleMinS, DryRunPct, MaxRunS, OverloadRatio,
  CtPlausRisePsi, CtPlausWindowS, MainsAlertS, MainsLossDelayS, FreezeF,
  UnmeteredDebounceS, UnmeteredAlertS, HydrantExpireS, DecayRatePsiMin, Buzzer,
  ValveMinOpenS,
  PStableBandPsi, PAutozeroMaxPsi, LpHoldS, AiFrozenS,
  InterlockTestS,
  UvChamberHighF,
  PumpTrendN, UnmeteredQuietS,
  Count
};

inline constexpr size_t kKeyCount = static_cast<size_t>(Key::Count);

enum class Type : uint8_t { Int, Real, Bool };

struct KeyInfo {
  const char* name;         // wire key, "uv_warmup_timeout_s"
  uint8_t     store_id;     // persisted record ID, 1–63. Never reused for another meaning
  Type        type;
  bool        has_default;  // false: set at commissioning, unset until then
  double      def;
  double      min;
  double      max;
  bool        persisted;    // false for diag_raw
  uint8_t     phase;        // 1 = 1A/1B, 2 = Phase 2
};
const KeyInfo& info(Key key);
// Parses a wire key. False, and *out unchanged, for anything else.
bool parse_key(const char* name, Key* out);
// The key a store ID belongs to. False for an ID no key uses (a dropped key).
bool key_for_store_id(uint8_t store_id, Key* out);

enum class SetError : uint8_t {
  Ok,
  WrongType,   // not finite, not a whole number for an Int key, or not 0/1 for a Bool
  OutOfRange,  // outside the §4.6 range
  CrossKey,    // breaks a rule between keys: lamp_alarm_d ≥ lamp_warn_d,
               // lp_warn_psi > lp_alarm_psi, pump_on_a > pump_off_a
};
const char* wire(SetError e);  // contract §4.7: "malformed" | "out_of_range" | "ok"

// Range and type check of one value, without cross-key rules.
SetError check(Key key, double value);

struct Change {
  Key    key;
  double value;
};

enum class ControlMode : uint8_t { Manual, Auto };  // contract §4.0; default Manual
const char* wire(ControlMode m);                    // "manual" | "auto"

// What each relay does through a warm reset (FR-A8, FW-23). Operating settings.
// A change moves no relay: the next reset uses it.
enum class UvReset : uint8_t { Off, Hold };                // default Hold
enum class ValveReset : uint8_t { Close, Reopen, Hold };   // default Reopen
const char* wire(UvReset v);     // "off" | "hold"
const char* wire(ValveReset v);  // "close" | "reopen" | "hold"
// With UV off the valve setting makes no difference.

// Feature activation (FR-C8; contract §4.0a). Operating settings. logic/features has what each setting allows. Values are stored: append, never reorder.
enum class Feature : uint8_t { Pressure, Pump, Mains, Droplet, Temperature, Count };
inline constexpr size_t kFeatureCount = static_cast<size_t>(Feature::Count);
enum class FeatureMode : uint8_t { Off, Observe, On };  // default, and if unreadable: Off
const char* wire(Feature f);      // "pressure" | "pump" | "mains" | "droplet" | "temperature"
const char* wire(FeatureMode m);  // "off" | "observe" | "on"
bool parse_feature(const char* name, Feature* out);
bool parse_feature_mode(const char* name, FeatureMode* out);

// Spare relays K2-K4 and spare inputs DI 6-8 (FR-A9, FR-DI4; contract §3.12). Each has an
// enable, an operating setting, default off. K1 and the AC relay have no value here.
// Values are stored as bits: append, never reorder.
enum class Spare : uint8_t { Relay2, Relay3, Relay4, Input6, Input7, Input8, Count };
inline constexpr size_t kSpareCount = static_cast<size_t>(Spare::Count);
const char* wire(Spare s);  // "relay2" ... "input8"
bool parse_spare(const char* name, Spare* out);

// One `cmd/setting` message (contract §4.6a), checked: `value` is one of the setting's own enum.
enum class Setting : uint8_t { ControlMode, UvReset, ValveReset, Feature, Spare, Alert };
struct SettingChange {
  Setting         setting = Setting::ControlMode;
  uint8_t         value   = 0;  // ControlMode, UvReset, ValveReset, FeatureMode, AlertNotify; Spare: 1 on
  Feature         feature = Feature::Count;
  Spare           spare   = Spare::Count;
  alerts::AlertId alert   = alerts::AlertId::Count;
};

// Whether an info alert notifies (FR-C8; contract §5.1). Default: what the catalog says.
// A safety alert has no such setting.
enum class AlertNotify : uint8_t { Default, LogOnly, Notify };
const char* wire(AlertNotify n);  // "default" | "log_only" | "notify"

inline constexpr size_t kDeviceIdMax = 32;  // contract: ^[a-z0-9_-]{1,32}$
bool valid_device_id(const char* id);

// The Droplet's topics are `<prefix>/state` and `<prefix>/health` (FR-FL1). Letters, digits, `-` and
// `_` only, so it's one topic level and never a wildcard.
inline constexpr size_t kDropletPrefixMax       = 32;
inline constexpr char   kDefaultDropletPrefix[] = "droplet-49B0";
bool valid_droplet_prefix(const char* p);

// The CT's output at the Waveshare, in volts per amp (FR-WP1, BN-07). Calibration: compare `current_a`
// with a clamp meter after replacing the CT or the Waveshare.
inline constexpr float kCtGainDefault = 0.473f;
inline constexpr float kCtGainMin     = 0.30f;
inline constexpr float kCtGainMax     = 0.70f;
bool valid_ct_gain(float v_per_a);  // false for NaN

// Network credentials (contract §1.5, FW-07). Local settings: set from the panel or the
// service console, never over MQTT, never published. Printable ASCII only, no spaces in
// the console's form, so a value is one console word.
inline constexpr size_t kSsidMax     = 32;
inline constexpr size_t kSecretMax   = 63;
inline constexpr size_t kHostMax     = 48;
inline constexpr size_t kUserMax     = 24;  // the five fit one 255-byte record
struct NetSettings {
  char     wifi_ssid[kSsidMax + 1];
  char     wifi_pass[kSecretMax + 1];
  char     mqtt_host[kHostMax + 1];
  uint16_t mqtt_port;  // 1883 by default
  char     mqtt_user[kUserMax + 1];
  char     mqtt_pass[kSecretMax + 1];
};
// Every string within its cap and printable ASCII without spaces, and port nonzero. Any
// string may be empty: unset, the default, leaves the network down (net_configured()).
bool valid_net(const NetSettings& n);
// True once Wi-Fi and the broker have been set (ssid and host non-empty).
bool net_configured(const NetSettings& n);

// The service console and OTA upload password (FR-DX6, FR-C5, task FW-19). A local
// setting like the credentials above. Empty, the default, keeps the network console shut:
// it's first set over USB on the bench.
inline constexpr size_t kConsolePassMin = 8;
inline constexpr size_t kConsolePassMax = 63;
// Empty, or kConsolePassMin to kConsolePassMax printable characters without spaces.
bool valid_console_pass(const char* p);

// Pressure calibration (FR-C3). `volts` is the transducer's output scaled to a 5.000 V supply;
// sensors/pressure maps points to psi. n == 0: uncalibrated, so the nominal transfer is used and
// the reading is marked.
inline constexpr size_t kCalChannels  = 2;  // P1, P2
inline constexpr size_t kCalMaxPoints = 8;
struct CalPoint {
  float volts;
  float psi;
};
struct ChannelCal {
  uint8_t  n;
  CalPoint pts[kCalMaxPoints];
};
// n ≤ kCalMaxPoints, every value finite, volts and psi strictly rising.
bool valid_cal(const ChannelCal& cal);

// Temperature calibration (FR-C7), per probe: tank, UV chamber, pipe air. R1 and R2 are the
// divider's resistors as measured, R2 then refined, in ohms. r1 == 0: uncalibrated, so
// probeCal() gives the nominal divider.
inline constexpr size_t kProbeCals  = 3;
inline constexpr float  kR1Nominal  = 1000.0f;
inline constexpr float  kR2Nominal  = 10000.0f;
struct ProbeCal {
  float r1;
  float r2;
  float offset_f;
};
// All zero, or r1 500–2000, r2 5000–20000 and offset_f within ±10.
bool valid_probe_cal(const ProbeCal& cal);

class Config {
 public:
  Config();  // compile-time defaults
  void reset();

  // --- tunables ---
  double   get(Key key) const { return values_[idx(key)]; }
  uint32_t u32(Key key) const;   // Int keys; 0 if unset
  float    real(Key key) const;  // Real keys; NaN if unset
  bool     flag(Key key) const;  // Bool keys
  // False only for a commissioning key never set.
  bool     isSet(Key key) const;

  // All are checked, against each other too, before any applies (FR-A5). On failure
  // nothing changes and *bad (if given) is the index of the first change at fault. Values
  // already in force don't move revision().
  SetError apply(const Change* changes, size_t n, size_t* bad = nullptr);
  SetError set(Key key, double value);

  // --- operating and local settings ---
  ControlMode controlMode() const { return control_mode_; }
  void        setControlMode(ControlMode m);
  UvReset     uvReset() const { return uv_reset_; }
  ValveReset  valveReset() const { return valve_reset_; }
  void        setUvReset(UvReset v);
  void        setValveReset(ValveReset v);
  FeatureMode feature(Feature f) const;  // Off for anything out of range
  void        setFeature(Feature f, FeatureMode m);
  bool        spareEnabled(Spare s) const;  // false for anything out of range
  void        setSpareEnabled(Spare s, bool on);
  AlertNotify alertNotify(alerts::AlertId id) const;
  // False, and nothing changes, for a safety alert: those always notify.
  bool        setAlertNotify(alerts::AlertId id, AlertNotify n);
  // The catalog's default with the saved setting over it. False for a safety alert.
  bool        alertLogOnly(alerts::AlertId id) const;
  const char* deviceId() const { return device_id_; }
  bool        setDeviceId(const char* id);
  const char* dropletPrefix() const { return droplet_prefix_; }
  bool        setDropletPrefix(const char* p);
  float       ctGain() const { return ct_gain_; }
  bool        setCtGain(float v_per_a);
  const ChannelCal& calibration(size_t ch) const { return cal_[ch < kCalChannels ? ch : 0]; }
  bool              setCalibration(size_t ch, const ChannelCal& cal);
  ProbeCal probeCal(size_t i) const;          // nominal while uncalibrated
  bool     probeCalibrated(size_t i) const { return i < kProbeCals && probe_cal_[i].r1 != 0; }
  bool     setProbeCal(size_t i, const ProbeCal& cal);  // all zero clears it
  const NetSettings& net() const { return net_; }
  bool               setNet(const NetSettings& n);
  const char*        consolePass() const { return console_pass_; }
  bool               setConsolePass(const char* p);

  // Bumps on every change to a persisted setting. The store commits when it moves.
  uint32_t revision() const { return revision_; }

  // For the store's loader: sets a value with no cross-key check and no revision bump.
  // False if the value fails check().
  bool loadValue(Key key, double value);
  // Resets any pair that breaks a cross-key rule to its defaults. Returns pairs reset.
  size_t repairCrossKeys();

 private:
  static size_t idx(Key k) { return static_cast<size_t>(k); }
  // On failure *a and *b (if given) are the pair that breaks its rule.
  static SetError crossCheck(const double* v, Key* a = nullptr, Key* b = nullptr);

  double      values_[kKeyCount];
  ControlMode control_mode_;
  UvReset     uv_reset_;
  ValveReset  valve_reset_;
  FeatureMode features_[kFeatureCount];
  bool        spares_[kSpareCount];
  AlertNotify notify_[alerts::kAlertCount];
  char        device_id_[kDeviceIdMax + 1];
  char        droplet_prefix_[kDropletPrefixMax + 1];
  float       ct_gain_;
  ChannelCal  cal_[kCalChannels];
  ProbeCal    probe_cal_[kProbeCals];
  NetSettings net_;
  char        console_pass_[kConsolePassMax + 1];
  uint32_t    revision_ = 0;
};

}  // namespace aqualink::config

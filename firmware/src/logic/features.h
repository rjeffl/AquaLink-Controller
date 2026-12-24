// SPDX-License-Identifier: MIT
//
// Feature activation (FR-C8, D34; contract §4.0a, §5.4). Task FW-25. SAFETY-RELEVANT: the only
// path from a feature to the interlock is mains_loss_hold().
//
// ARDUINO-FREE: builds under env:native (FR-DX4). config::Config holds the settings; this says
// what each one allows.
//
// | Setting          | measures(), entities | alerts            | acts                       |
// |------------------|----------------------|-------------------|----------------------------|
// | off (default)    | no                   | dropped           | no                         |
// | observe          | yes                  | listed, log-only  | no                         |
// | on               | yes                  | per alert setting | `mains` only (FR-PW4)      |
//
// **Adding a feature's code** (FW-09 and later):
// - Run the module, and publish its topics, only while measures() is true.
// - Raise its alerts in the registry as usual. gate() already drops or mutes them; give a new
//   alert its row in features.cpp and contract §5.4.
// - Put its Discovery rows in the feature's table (comms/discovery.cpp), and a new §4.6 key its feature
//   in key_feature().
// - Clear what it learns or counts in Controller::benchDataReset() (FR-C9).
// - Pass nothing to logic/interlock.

#pragma once

#include <cstdint>

#include "config/config.h"
#include "logic/alerts.h"

namespace aqualink::features {

inline bool measures(const config::Config& cfg, config::Feature f) {
  return cfg.feature(f) != config::FeatureMode::Off;
}

enum class Gate : uint8_t {
  Drop,     // a feature it needs is off: not raised
  LogOnly,  // one is at observe: listed, never notified
  Open,     // the alert's own setting decides
};
// Safety alerts and alerts of no feature are always Open.
Gate gate(const config::Config& cfg, alerts::AlertId id);

// Sets every info alert's suppression and log-only state from the configuration. Safety alerts
// are untouched. Call at boot, before any raise, and each logic tick.
void apply(const config::Config& cfg, alerts::AlertRegistry& reg, alerts::Now now);

// FR-PW4: `requested` is the power module's decision. It reaches the interlock only with
// `mains` at `on`.
inline bool mains_loss_hold(const config::Config& cfg, bool requested) {
  return requested && cfg.feature(config::Feature::Mains) == config::FeatureMode::On;
}

// The feature a tunable belongs to, for Discovery. False for one that's always offered.
bool key_feature(config::Key key, config::Feature* out);

}  // namespace aqualink::features

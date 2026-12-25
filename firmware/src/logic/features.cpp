// SPDX-License-Identifier: MIT
//
// Feature activation (FR-C8). Task FW-25. Arduino-free.

#include "logic/features.h"

namespace aqualink::features {

namespace {

using alerts::AlertId;
using config::Feature;
using config::FeatureMode;
using config::Key;

constexpr uint8_t bit(Feature f) { return static_cast<uint8_t>(1u << static_cast<uint8_t>(f)); }

constexpr uint8_t kPressure    = bit(Feature::Pressure);
constexpr uint8_t kPump        = bit(Feature::Pump);
constexpr uint8_t kMains       = bit(Feature::Mains);
constexpr uint8_t kDroplet     = bit(Feature::Droplet);
constexpr uint8_t kTemperature = bit(Feature::Temperature);

// Contract §5.4. `any`: hardware several features share, so one of them is enough.
struct Needs {
  uint8_t mask;
  bool    any;
};

Needs needs(AlertId id) {
  switch (id) {
    case AlertId::PressureSensorP1:
    case AlertId::PressureSensorP2:
    case AlertId::LowPressure:
    case AlertId::PressureSwitchTripped:  // without `pump`, DI 4 stands in (FR-P9)
    case AlertId::AwayDecay:          return {kPressure, false};
    case AlertId::PumpStartDegraded:
    case AlertId::PumpShortCycle:
    case AlertId::PumpDryRun:
    case AlertId::PumpOverload:       return {kPump, false};
    case AlertId::CtFault:            return {kPump | kPressure, false};
    case AlertId::UnmeteredDraw:      return {kPump | kDroplet, false};
    case AlertId::PressureDecay:      return {kPressure | kDroplet, false};
    case AlertId::GeneratorFail:
    case AlertId::MainsLossShutdown:  return {kMains, false};
    case AlertId::FreezeRisk:
    case AlertId::UvChamberHot:
    case AlertId::TempProbe:          return {kTemperature, false};
    case AlertId::TransducerRail:     return {kPressure | kTemperature, true};
    case AlertId::ModbusComm:         return {kPressure | kPump | kTemperature, true};
    // Always active. Listed so that a new alert has to be placed here (-Wswitch).
    case AlertId::UvFault:
    case AlertId::UvSenseFault:
    case AlertId::ValveCircuitFault:
    case AlertId::ValveBranchFault:
    case AlertId::LampAge:
    case AlertId::UnexpectedReset:
    case AlertId::ConfigReset:
    case AlertId::ValveCloseUnconfirmed:
    case AlertId::InterlockFault:
    case AlertId::SaveFailed:
    case AlertId::Count:              break;
  }
  return {0, false};
}

}  // namespace

Gate gate(const config::Config& cfg, AlertId id) {
  const Needs n = needs(id);
  if (n.mask == 0) return Gate::Open;
  FeatureMode lowest  = FeatureMode::On;
  FeatureMode highest = FeatureMode::Off;
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    const Feature f = static_cast<Feature>(i);
    if ((n.mask & bit(f)) == 0) continue;
    const FeatureMode m = cfg.feature(f);
    if (m < lowest) lowest = m;
    if (m > highest) highest = m;
  }
  switch (n.any ? highest : lowest) {
    case FeatureMode::On:      return Gate::Open;
    case FeatureMode::Observe: return Gate::LogOnly;
    default:                   return Gate::Drop;
  }
}

void apply(const config::Config& cfg, alerts::AlertRegistry& reg, alerts::Now now) {
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    const AlertId id = static_cast<AlertId>(i);
    if (alerts::info(id).cls == alerts::AlertClass::Safety) continue;
    const Gate g = gate(cfg, id);
    reg.setSuppressed(id, g == Gate::Drop, now);
    // A dropped alert stays muted too, so nothing between the two calls could notify.
    reg.setLogOnly(id, g != Gate::Open || cfg.alertLogOnly(id));
  }
}

bool key_feature(Key key, Feature* out) {
  switch (key) {
    case Key::PWindowS:
    case Key::PDeadbandPsi:
    case Key::PAutozeroDwellS:
    case Key::PAutozeroStaleDwellS:
    case Key::PAutozeroN:
    case Key::LpWarnPsi:
    case Key::LpAlarmPsi:
    case Key::LpTripDebounceS:
    case Key::PStableBandPsi:
    case Key::PAutozeroMaxPsi:
    case Key::LpHoldS:
    case Key::DecayRatePsiMin:     *out = Feature::Pressure;    return true;
    case Key::PumpOnA:
    case Key::PumpOffA:
    case Key::PumpStartWindowS:
    case Key::SurgeEndRatio:
    case Key::PumpStartMargin:
    case Key::PumpTrendN:
    case Key::ShortCyclePerH:
    case Key::ShortCycleMinS:
    case Key::DryRunPct:
    case Key::MaxRunS:
    case Key::OverloadRatio:
    case Key::CtPlausRisePsi:
    case Key::CtPlausWindowS:      *out = Feature::Pump;        return true;
    case Key::MainsAlertS:
    case Key::MainsLossDelayS:     *out = Feature::Mains;       return true;
    case Key::FlowDeadbandGpm:
    case Key::QualifyMinGpm:
    case Key::UnmeteredDebounceS:
    case Key::UnmeteredAlertS:
    case Key::UnmeteredQuietS:
    case Key::HydrantExpireS:      *out = Feature::Droplet;     return true;
    case Key::FreezeF:
    case Key::UvChamberHighF:      *out = Feature::Temperature; return true;
    case Key::UvWarmupTimeoutS:
    case Key::UvMinOnS:
    case Key::UvMinOffS:
    case Key::UvSenseSettleS:
    case Key::LampWarnD:
    case Key::LampAlarmD:
    case Key::ValveDwellS:
    case Key::ValveFaultDebounceS:
    case Key::AwayStaleS:
    case Key::DiagRaw:
    case Key::Buzzer:
    case Key::ValveMinOpenS:
    case Key::InterlockTestS:
    case Key::AiFrozenS:  // pressure, pump and temperature share the module
    case Key::Count:               break;
  }
  return false;
}

}  // namespace aqualink::features

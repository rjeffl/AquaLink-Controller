// SPDX-License-Identifier: MIT
//
// Water and pipe-air temperatures (FR-T1 to FR-T4). Task FW-24. Arduino-free.

#include "sensors/temperature.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace aqualink::temperature {

using alerts::AlertId;
using alerts::Severity;
using config::Key;

namespace {

constexpr float kT25K = 298.15f;

float kelvin(float f) { return (f - 32.0f) / 1.8f + 273.15f; }

const char* label(size_t i) {
  static constexpr const char* kLabel[kProbes] = {"tank", "UV chamber", "pipe air"};
  return kLabel[i];
}

}  // namespace

const char* wire(Probe p) {
  switch (p) {
    case Probe::Tank:      return "tank";
    case Probe::UvChamber: return "uv_chamber";
    case Probe::PipeAir:   return "pipe_air";
    case Probe::Count:     break;
  }
  return "";
}

const char* wire(Fault f) {
  switch (f) {
    case Fault::Open:   return "open";
    case Fault::Short:  return "short";
    case Fault::Rail:   return "rail";
    case Fault::Modbus: return "modbus";
    case Fault::None:   break;
  }
  return "";
}

float fahrenheit(float ohm) {
  if (!(ohm > 0)) return NAN;
  const float k = 1.0f / (1.0f / kT25K + std::log(ohm / kR25Ohm) / kBeta);
  return (k - 273.15f) * 1.8f + 32.0f;
}

float ohmAt(float f) {
  return kR25Ohm * std::exp(kBeta * (1.0f / kelvin(f) - 1.0f / kT25K));
}

float resistance(float ratio, float r1, float r2) { return r2 * (1.0f - ratio) / ratio - r1; }

bool Monitor::Hold::update(bool want, uint64_t t) {
  if (want == on) {
    pending = false;
    return false;
  }
  if (!pending) since = t;
  pending = true;
  if (t - since < (on ? kClearMs : kRaiseMs)) return false;
  on      = want;
  pending = false;
  return true;
}

void Monitor::clear(Ch& c) {
  for (Bucket& b : c.b) b = Bucket{};
  c.filling = false;
}

void Monitor::sample(const analog::Frame& f) {
  if (fe_.status() != analog::Status::Ok) {
    for (Ch& c : ch_) c = Ch{};
    return;
  }
  const uint64_t t    = fe_.timeMs();
  const float    rail = f.mv[analog::kAiRail];
  for (size_t i = 0; i < kProbes; ++i) {
    Ch&                   c   = ch_[i];
    const config::ProbeCal cal = cfg_.probeCal(i);
    const float           x   = f.mv[kAiFirst + i] / rail;
    c.last                    = x;
    const Fault bad = x < kOpenRatio                              ? Fault::Open
                      : resistance(x, cal.r1, cal.r2) < kShortOhm ? Fault::Short
                                                                  : Fault::None;
    if (bad != Fault::None) {
      if (!c.suspect) c.bad_since = t;
      c.suspect    = true;
      c.recovering = false;
      if (c.fault != Fault::None || t - c.bad_since >= analog::kFaultMs) {
        c.fault = bad;
        clear(c);
      }
      continue;
    }
    c.suspect = false;
    if (c.fault != Fault::None) {
      if (!c.recovering) c.good_since = t;
      c.recovering = true;
      if (t - c.good_since < analog::kRecoverMs) continue;
      c.fault      = Fault::None;
      c.recovering = false;
    }
    if (!c.filling) c.since = t;
    c.filling            = true;
    const uint64_t slot  = t / kBucketMs;
    Bucket&        b     = c.b[slot % kBuckets];
    if (b.slot != slot || b.n == 0) b = Bucket{slot, 0, 0};
    b.sum += x;
    ++b.n;
  }
}

Reading Monitor::read(size_t i, uint64_t t) const {
  Reading                    r;
  const Ch&                  c  = ch_[i];
  const analog::Status       st = fe_.status();
  if (st == analog::Status::CommLost) r.fault = Fault::Modbus;
  if (st == analog::Status::RailOut) r.fault = Fault::Rail;
  if (st != analog::Status::Ok) return r;
  r.fault = c.fault;
  r.ratio = c.last;
  if (c.fault != Fault::None || !c.filling || t - c.since < kWindowMs) return r;
  const uint64_t cur = t / kBucketMs;
  double         sum = 0;
  uint32_t       n   = 0;
  for (const Bucket& b : c.b) {
    if (b.n == 0 || b.slot + kBuckets <= cur) continue;
    sum += b.sum;
    n += b.n;
  }
  if (n == 0) return r;
  const config::ProbeCal cal = cfg_.probeCal(i);
  r.ratio  = static_cast<float>(sum / n);
  r.ohm    = resistance(r.ratio, cal.r1, cal.r2);
  r.f      = fahrenheit(r.ohm) + cal.offset_f;
  r.r2_32f = r.ratio * (cal.r1 + ohmAt(32.0f - cal.offset_f)) / (1.0f - r.ratio);
  return r;
}

void Monitor::tickFreeze(uint64_t t, clock::Now now) {
  const float limit   = static_cast<float>(cfg_.u32(Key::FreezeF));
  bool        changed = false;
  for (Probe p : {Probe::Tank, Probe::PipeAir}) {
    const size_t i = static_cast<size_t>(p);
    const float  f = view_.p[i].f;
    Hold&        h = cold_[i];
    if (!std::isfinite(f)) {
      h.pending = false;
      continue;
    }
    changed = h.update(f < limit + (h.on ? kHystF : 0), t) || changed;
  }
  if (!changed) return;

  const size_t tank = static_cast<size_t>(Probe::Tank), air = static_cast<size_t>(Probe::PipeAir);
  if (!cold_[tank].on && !cold_[air].on) {
    alerts_.resolve(AlertId::FreezeRisk, now);
    return;
  }
  char why[alerts::kReasonCap];
  std::snprintf(why, sizeof why, "%s%s%s below %.0f F", cold_[tank].on ? label(tank) : "",
                cold_[tank].on && cold_[air].on ? " and " : "", cold_[air].on ? label(air) : "",
                static_cast<double>(limit));
  alerts_.raise(AlertId::FreezeRisk, Severity::Alarm, why, now);
}

void Monitor::tickUvHot(uint64_t t, clock::Now now) {
  if (!cfg_.isSet(Key::UvChamberHighF)) {
    if (hot_.on) alerts_.resolve(AlertId::UvChamberHot, now);
    hot_ = Hold{};
    return;
  }
  const float f = view_.p[static_cast<size_t>(Probe::UvChamber)].f;
  if (!std::isfinite(f)) {
    hot_.pending = false;
    return;
  }
  const float limit = static_cast<float>(cfg_.u32(Key::UvChamberHighF));
  if (!hot_.update(f > limit - (hot_.on ? kHystF : 0), t)) return;
  if (!hot_.on) {
    alerts_.resolve(AlertId::UvChamberHot, now);
    return;
  }
  char why[alerts::kReasonCap];
  std::snprintf(why, sizeof why, "UV chamber %.1f F, above %.0f F", static_cast<double>(f),
                static_cast<double>(limit));
  alerts_.raise(AlertId::UvChamberHot, Severity::Warning, why, now);
}

void Monitor::tickProbes(clock::Now now) {
  for (size_t i = 0; i < kProbes; ++i) {
    const Reading& r = view_.p[i];
    if (r.fault == Fault::Open || r.fault == Fault::Short) bad_[i] = r.fault;
    if (std::isfinite(r.f)) bad_[i] = Fault::None;
  }
  char   why[alerts::kReasonCap] = {};
  size_t n                       = 0;
  for (size_t i = 0; i < kProbes; ++i) {
    if (bad_[i] == Fault::None || n >= sizeof why) continue;
    n += static_cast<size_t>(std::snprintf(why + n, sizeof why - n, "%s%s %s", n ? ", " : "",
                                           label(i), wire(bad_[i])));
  }
  if (std::strcmp(why, probe_why_) == 0) return;
  std::memcpy(probe_why_, why, sizeof why);
  if (why[0] == '\0') {
    alerts_.resolve(AlertId::TempProbe, now);
  } else {
    alerts_.raise(AlertId::TempProbe, Severity::Warning, why, now);
  }
}

void Monitor::tick(uint32_t, clock::Now now) {
  // FrontEnd::tick() has run, so its time and status are current. A gap or a bad rail ends
  // every average and timer; alerts stay as they were.
  if (fe_.status() != analog::Status::Ok) {
    for (Ch& c : ch_) c = Ch{};
  }
  const uint64_t t = fe_.timeMs();
  for (size_t i = 0; i < kProbes; ++i) view_.p[i] = read(i, t);
  tickFreeze(t, now);
  tickUvHot(t, now);
  tickProbes(now);
}

void Monitor::stop(clock::Now now) {
  if (cold_[static_cast<size_t>(Probe::Tank)].on || cold_[static_cast<size_t>(Probe::PipeAir)].on) {
    alerts_.resolve(AlertId::FreezeRisk, now);
  }
  if (hot_.on) alerts_.resolve(AlertId::UvChamberHot, now);
  if (probe_why_[0] != '\0') alerts_.resolve(AlertId::TempProbe, now);
  for (size_t i = 0; i < kProbes; ++i) {
    ch_[i]   = Ch{};
    cold_[i] = Hold{};
    bad_[i]  = Fault::None;
  }
  hot_          = Hold{};
  probe_why_[0] = '\0';
  view_         = View{};
}

bool show(const View& v, size_t i, char* out, size_t cap) {
  if (i >= kProbes) return false;
  const Reading& r    = v.p[i];
  const char*    name = wire(static_cast<Probe>(i));
  if (std::isfinite(r.f)) {
    std::snprintf(out, cap, "%s %.1f F ratio=%.4f ohm=%.0f r2_for_32F=%.0f", name,
                  static_cast<double>(r.f), static_cast<double>(r.ratio),
                  static_cast<double>(r.ohm), static_cast<double>(r.r2_32f));
  } else {
    const char* why = r.fault == Fault::None ? "no reading yet" : wire(r.fault);
    if (std::isfinite(r.ratio)) {
      std::snprintf(out, cap, "%s unknown: %s ratio=%.4f", name, why, static_cast<double>(r.ratio));
    } else {
      std::snprintf(out, cap, "%s unknown: %s", name, why);
    }
  }
  return true;
}

}  // namespace aqualink::temperature

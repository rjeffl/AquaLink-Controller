// SPDX-License-Identifier: MIT
//
// Droplet ingest. Task FW-13. The header has the rules. Arduino-free.

#include "comms/droplet.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace aqualink::droplet {
namespace {

// Far past what 45 s can deliver through a 3/4" pipe, either way.
constexpr double kMaxVolumeMl = 100000;

// "state" or "health" of a topic under the prefix, or nullptr.
const char* leaf(const char* prefix, const char* topic) {
  const size_t n = std::strlen(prefix);
  if (n == 0 || std::strncmp(topic, prefix, n) != 0 || topic[n] != '/') return nullptr;
  const char* l = topic + n + 1;
  return std::strcmp(l, "state") == 0 || std::strcmp(l, "health") == 0 ? l : nullptr;
}

bool is(const uint8_t* p, size_t len, const char* word) {
  return len == std::strlen(word) && std::memcmp(p, word, len) == 0;
}

int32_t age_s(uint64_t now, uint64_t then) {
  return static_cast<int32_t>(std::min<uint64_t>((now - then) / 1000, INT32_MAX));
}

}  // namespace

bool is_topic(const char* prefix, const char* topic) { return leaf(prefix, topic) != nullptr; }

bool parse(const char* prefix, const char* topic, const uint8_t* p, size_t len, bool retained,
           Message* out) {
  const char* l = leaf(prefix, topic);
  if (l == nullptr || retained) return false;
  *out = Message{};
  if (l[0] == 'h') {
    if (len > kMaxPayload) return false;
    if (is(p, len, "online")) {
      out->kind = Kind::Online;
    } else if (is(p, len, "offline")) {
      out->kind = Kind::Offline;
    } else {
      return false;
    }
    return true;
  }
  if (len > kMaxPayload) return true;  // Bad
  JsonDocument doc;
  if (deserializeJson(doc, p, len) != DeserializationError::Ok) return true;
  const JsonVariantConst v = doc["volume"];
  if (!v.is<double>()) return true;
  const double ml = v.as<double>();
  if (!(std::fabs(ml) <= kMaxVolumeMl)) return true;
  out->kind      = Kind::State;
  out->volume_ml = static_cast<float>(ml);
  out->flow_lpm  = doc["flow"] | 0.0f;
  return true;
}

// --- time and freshness -----------------------------------------------------------------

uint64_t Monitor::at(uint32_t t_ms) {
  if (!started_) {
    started_ = true;
    t_       = (1ull << 32) + t_ms;  // room for a reading older than the first
  }
  const uint64_t t = t_ + static_cast<int64_t>(static_cast<int32_t>(t_ms - static_cast<uint32_t>(t_)));
  t_               = std::max(t_, t);
  return t;
}

bool Monitor::healthLate(uint64_t t) const {
  return offline_ || t - std::min(t, have_health_ ? health_at_ : first_at_) > kHealthFreshMs;
}

bool Monitor::stateLate(uint64_t t) const {
  return t - std::min(t, have_state_ ? state_at_ : first_at_) > kStateFreshMs;
}

void Monitor::forget() {
  view_        = View{};
  have_health_ = have_state_ = offline_ = false;
  breakChain();
}

// What comes next can't be measured from the last message.
void Monitor::breakChain() {
  chained_ = have_last_ = false;
  raw_gpm_ = NAN;
}

void Monitor::stop(clock::Now) {
  forget();
  started_ = false;
}

void Monitor::link(uint32_t n) {
  if (n == link_) return;
  link_ = n;
  const Interval last = view_.interval;  // it was measured: only what comes next is unknown
  forget();
  view_.interval = last;
}

// --- messages ---------------------------------------------------------------------------

void Monitor::message(const Message& m, clock::Now now) {
  if (static_cast<int32_t>(m.link - link_) < 0) return;
  link(m.link);
  const uint64_t t = at(m.t_ms);
  if (!have_health_ && !have_state_) first_at_ = t;
  // A lapse that began and ended between two ticks.
  if (healthLate(t) || stateLate(t)) breakChain();
  switch (m.kind) {
    case Kind::Online:
      have_health_ = true;
      offline_     = false;
      health_at_   = t;
      break;
    case Kind::Offline:
      if (!have_health_) health_at_ = t;
      have_health_ = offline_ = true;
      breakChain();
      break;
    case Kind::State: onState(m, t, now); break;
    case Kind::Bad:   breakChain(); break;
  }
}

void Monitor::onState(const Message& m, uint64_t t, clock::Now now) {
  const uint64_t gap  = have_state_ && t > state_at_ ? t - state_at_ : 0;
  const bool     soon = have_state_ && gap < kMinIntervalMs;
  if (soon && m.volume_ml == last_ml_ && m.flow_lpm == last_lpm_) return;  // a repeat

  const bool chained = chained_;
  have_state_        = true;
  state_at_          = std::max(state_at_, t);
  last_ml_           = m.volume_ml;
  last_lpm_          = m.flow_lpm;
  chained_           = true;
  Span s             = cur_;
  cur_               = Span{};
  cur_.start         = state_at_;
  if (!chained || (soon && !have_last_)) return;  // no start to measure from

  if (soon) {
    s.start = last_.start;
    s.ml    = last_.ml;
    s.dp_sum += last_.dp_sum;
    s.dp_n   += last_.dp_n;
    s.dp_ok  = s.dp_ok && last_.dp_ok;
    s.steady = false;
  }
  s.ml += static_cast<double>(m.volume_ml);
  last_      = s;
  have_last_ = true;

  const double dur_s = static_cast<double>(state_at_ - s.start) / 1000;
  raw_gpm_           = static_cast<float>(s.ml / static_cast<double>(kMlPerGal) / (dur_s / 60));

  Interval& iv   = view_.interval;
  iv.seq         = ++seq_;
  iv.end_unix_s  = now.unix_s;
  iv.dur_s       = static_cast<float>(dur_s);
  iv.flow_gpm    = raw_gpm_;
  iv.dp_mean_psi = s.dp_ok && s.dp_n > 0 ? static_cast<float>(s.dp_sum / s.dp_n) : NAN;
  iv.qualifying  = std::isfinite(iv.dp_mean_psi) && s.steady && have_health_ && !healthLate(t) &&
                  raw_gpm_ > cfg_.real(config::Key::QualifyMinGpm);
}

// --- logic tick -------------------------------------------------------------------------

void Monitor::tick(const Inputs& in, clock::Now) {
  const uint64_t t = at(in.t_ms);
  if (!have_health_ && !have_state_) {
    return;  // nothing yet: all unknown
  }
  const bool late = healthLate(t) || stateLate(t);
  if (late) breakChain();
  view_.fresh        = late ? 0 : have_health_ && have_state_ ? 1 : -1;
  view_.health_age_s = have_health_ ? age_s(t, std::min(t, health_at_)) : -1;
  view_.state_age_s  = have_state_ ? age_s(t, std::min(t, state_at_)) : -1;
  view_.flow_gpm     = view_.fresh != 1 || std::isnan(raw_gpm_)                   ? NAN
                       : raw_gpm_ < cfg_.real(config::Key::FlowDeadbandGpm) ? 0.0f
                                                                            : raw_gpm_;

  if (std::isfinite(in.dp_psi)) {
    cur_.dp_sum += static_cast<double>(in.dp_psi);
    ++cur_.dp_n;
  } else {
    cur_.dp_ok = false;
  }
  // Written so that a NaN isn't steady.
  if (!(std::fabs(in.p1_slope) <= kMaxSlope && std::fabs(in.p2_slope) <= kMaxSlope &&
        std::fabs(in.p1_slope - in.p2_slope) <= kMaxDpSlope)) {
    cur_.steady = false;
  }
}

// --- console ----------------------------------------------------------------------------

bool show(const View& v, size_t i, char* out, size_t cap) {
  const Interval& iv = v.interval;
  switch (i) {
    case 0:
      std::snprintf(out, cap, "droplet fresh=%s state_age_s=%d health_age_s=%d",
                    v.fresh < 0 ? "unknown" : v.fresh ? "yes" : "no",
                    static_cast<int>(v.state_age_s), static_cast<int>(v.health_age_s));
      return true;
    case 1:
      if (std::isnan(v.flow_gpm)) {
        std::snprintf(out, cap, "flow=unknown");
      } else {
        std::snprintf(out, cap, "flow=%.2f gpm", static_cast<double>(v.flow_gpm));
      }
      return true;
    case 2:
      if (iv.seq == 0) {
        std::snprintf(out, cap, "interval: none yet");
      } else {
        std::snprintf(out, cap, "interval seq=%u dur_s=%.1f flow_gpm=%.3f dp_mean_psi=%.2f qualifying=%d",
                      static_cast<unsigned>(iv.seq), static_cast<double>(iv.dur_s),
                      static_cast<double>(iv.flow_gpm), static_cast<double>(iv.dp_mean_psi),
                      iv.qualifying);
      }
      return true;
    default: return false;
  }
}

}  // namespace aqualink::droplet

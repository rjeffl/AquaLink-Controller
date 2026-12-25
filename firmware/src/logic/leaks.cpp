// SPDX-License-Identifier: MIT
//
// Unmetered draw, hydrant toggle, passive decay and the away decay test. Task FW-16. The header has
// the rules.

#include "logic/leaks.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "log/log.h"
#include "logic/features.h"
#include "sensors/pump.h"

namespace aqualink::leaks {

using alerts::AlertId;
using config::Feature;
using config::Key;

namespace {

constexpr const char* kTag = "leaks";

constexpr uint8_t kMagic[4] = {'A', 'Q', 'L', 'K'};
constexpr uint8_t kVersion  = 1;
// Magic, version, have, exceeded, 0; baseline, start, dur, drop, rate, the result's baseline; CRC.
constexpr size_t kLen = 8 + 4 + 8 + 4 + 4 + 4 + 4 + 4;

void put(uint8_t*& p, uint64_t v, int bytes) {
  for (int i = 0; i < bytes; ++i) *p++ = static_cast<uint8_t>(v >> (8 * i));
}
uint64_t get(const uint8_t*& p, int bytes) {
  uint64_t v = 0;
  for (int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(*p++) << (8 * i);
  return v;
}
void put_f(uint8_t*& p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, sizeof u);
  put(p, u, 4);
}
float get_f(const uint8_t*& p) {
  const uint32_t u = static_cast<uint32_t>(get(p, 4));
  float          f;
  std::memcpy(&f, &u, sizeof f);
  return f;
}

bool quiet_window(int64_t unix_s) {
  if (unix_s == 0) return false;
  uint32_t since = 0;
  pump::local_day(unix_s, &since);
  return since >= kQuietFromS && since < kQuietToS;
}

bool known(const pressure::Channel& c) {
  return c.valid && std::isfinite(c.slope) && std::isfinite(c.mean);
}

int32_t to_i32(uint32_t v) { return static_cast<int32_t>(std::min<uint32_t>(v, INT32_MAX)); }

}  // namespace

bool Monitor::measures(Feature f) const { return features::measures(cfg_, f); }

// The registry drops an alert while a feature it needs is off, so it has to be raised again after.
void Monitor::alert(AlertId id, bool* raised, bool want, const char* reason, clock::Now now) {
  if (features::gate(cfg_, id) == features::Gate::Drop) want = false;
  if (want == *raised) return;
  *raised = want;
  if (want) {
    alerts_.raise(id, alerts::info(id).default_severity, reason, now);
  } else {
    alerts_.resolve(id, now);
  }
}

View Monitor::view() const {
  View v = view_;
  if (!measures(Feature::Pressure)) v.away = AwayTest{};
  return v;
}

void Monitor::tick(const Inputs& in, clock::Now now) {
  const uint32_t dt = started_ ? now.mono_s - last_s_ : 0;
  started_          = true;
  last_s_           = now.mono_s;
  if (unread_ && now.mono_s - last_read_s_ >= kReadRetryS) {
    last_read_s_ = now.mono_s;
    load();
  }
  const bool message = in.droplet.interval.seq != seq_;
  seq_               = in.droplet.interval.seq;

  tickHydrant(now);
  tickDraw(in, message, dt, now);
  tickDecay(in, message, now);
  tickTest(in, now);
  if (urgent_ || (dirty_ && now.mono_s - last_commit_s_ >= kCommitIntervalS)) commit(now);
}

// --- hydrant toggle (FR-D2) -------------------------------------------------------------

bool Monitor::hydrant(bool on, clock::Now now) {
  if (!measures(Feature::Droplet)) return false;
  hydrant_ = on;
  if (on) hydrant_until_ = now.mono_s + cfg_.u32(Key::HydrantExpireS);
  LOG_I(kTag, "hydrant=%s", on ? "on" : "off");
  tickHydrant(now);
  return true;
}

void Monitor::tickHydrant(clock::Now now) {
  if (hydrant_ && static_cast<int32_t>(now.mono_s - hydrant_until_) >= 0) {
    hydrant_ = false;
    LOG_I(kTag, "hydrant toggle expired");
  }
  view_.hydrant           = !measures(Feature::Droplet) ? -1 : hydrant_ ? 1 : 0;
  view_.hydrant_expires_s = hydrant_ ? to_i32(hydrant_until_ - now.mono_s) : -1;
}

// --- unmetered draw (FR-D1, FR-D3) ------------------------------------------------------

void Monitor::dropDraw() {
  pending_ = draw_ = draw_gap_ = escalated_ = false;
  draw_s_ = unexpected_s_ = 0;
  view_.unmetered_draw    = -1;
  view_.unmetered_draw_s  = -1;
}

void Monitor::tickDraw(const Inputs& in, bool message, uint32_t dt, clock::Now now) {
  const float flow    = in.droplet.flow_gpm;
  const bool  flowing = in.droplet.fresh == 1 && !std::isnan(flow) && flow != 0;
  const bool  no_flow = in.droplet.fresh == 1 && flow == 0;
  // Unknown while Droplet is stale, even with the pump off (FR-D1).
  if (!flowing && (!no_flow || in.pump_on < 0)) {
    pending_                = false;
    view_.unmetered_draw    = -1;
    view_.unmetered_draw_s  = -1;
    if (draw_ && !draw_gap_) {
      draw_gap_       = true;
      draw_gap_since_ = now.mono_s;
    }
    return;  // the alert stays as it was
  }
  const bool resumed = draw_gap_;
  if (draw_gap_ && now.mono_s - draw_gap_since_ > kGapS) dropDraw();
  draw_gap_ = false;

  if (flowing || in.pump_on == 0) {
    dropDraw();
  } else if (!draw_) {
    if (!pending_) {
      pending_       = true;
      pending_since_ = now.mono_s;
    } else if (message && now.mono_s - pending_since_ >= cfg_.u32(Key::UnmeteredDebounceS)) {
      pending_ = false;
      draw_    = true;
      LOG_I(kTag, "unmetered draw");
    }
  } else if (!resumed) {
    draw_s_ += dt;
    if (!hydrant_) unexpected_s_ += dt;
  }
  view_.unmetered_draw   = draw_ ? 1 : 0;
  view_.unmetered_draw_s = draw_ ? to_i32(draw_s_) : -1;

  char reason[alerts::kReasonCap] = "";
  if (hydrant_) {
    escalated_    = false;
    unexpected_s_ = 0;
  } else if (draw_ && !escalated_) {
    const uint32_t limit = cfg_.u32(Key::UnmeteredAlertS);
    const uint32_t night = cfg_.u32(Key::UnmeteredQuietS);
    if (in.away) {
      std::snprintf(reason, sizeof reason, "Pump on with no metered flow while away");
    } else if (unexpected_s_ >= night && quiet_window(now.unix_s)) {
      std::snprintf(reason, sizeof reason, "Pump on with no metered flow for %u min at night",
                    static_cast<unsigned>(night / 60));
    } else if (unexpected_s_ >= limit) {
      std::snprintf(reason, sizeof reason, "Pump on with no metered flow for %u min",
                    static_cast<unsigned>(limit / 60));
    }
    escalated_ = reason[0] != '\0';
  }
  // A feature that comes back finds the draw already escalated.
  alert(AlertId::UnmeteredDraw, &draw_alert_, escalated_,
        reason[0] ? reason : "Pump on with no metered flow", now);
}

// --- passive decay (FR-D4) --------------------------------------------------------------

void Monitor::dropDecay() {
  quiet_ = anchored_  = false;
  view_.decay_psi_min = NAN;
}

void Monitor::tickDecay(const Inputs& in, bool message, clock::Now now) {
  const pressure::Channel& p1 = in.pressure.p[0];
  if (in.away || !in.valve_powered || in.pump_on != 0 || in.droplet.fresh != 1 ||
      !(in.droplet.flow_gpm == 0) || !known(p1)) {
    dropDecay();
  } else if (!quiet_) {
    quiet_       = true;
    quiet_since_ = now.mono_s;
  } else if (message && !anchored_) {
    if (now.mono_s - quiet_since_ >= std::max(kDecaySettleS, cfg_.u32(Key::PWindowS))) {
      anchored_   = true;
      anchor_s_   = now.mono_s;
      anchor_psi_ = p1.mean;
    }
  } else if (message) {
    const uint32_t span = now.mono_s - anchor_s_;
    const float    drop = anchor_psi_ - p1.mean;
    if (span >= kDecaySpanS || (span > 0 && drop >= kDecayDropPsi)) {
      view_.decay_psi_min = drop * 60 / static_cast<float>(span);
      anchor_s_           = now.mono_s;
      anchor_psi_         = p1.mean;
      decaying_           = view_.decay_psi_min > cfg_.real(Key::DecayRatePsiMin);  // false if unset
    }
  }
  char reason[alerts::kReasonCap] = "";
  if (decaying_ && !decay_alert_) {
    std::snprintf(reason, sizeof reason, "Pressure falling with no flow and the pump off");
  }
  alert(AlertId::PressureDecay, &decay_alert_, decaying_, reason, now);
}

// --- away decay test (FR-D5) ------------------------------------------------------------

// The test in progress has something to say.
bool Monitor::counts() const {
  return test_ == Test::Running && test_dur_ > 0 &&
         (test_dur_ >= kTestMinS || test_psi_ - test_last_psi_ >= kTestDropPsi);
}

void Monitor::report(clock::Now now) {
  if (!counts()) return;
  AwayTest& a = view_.away;
  if (test_unix_ == 0 && now.unix_s != 0) test_unix_ = now.unix_s - (now.mono_s - test_start_);
  a.have             = true;
  a.start_unix_s     = test_unix_;
  a.dur_s            = to_i32(test_dur_);
  a.drop_psi         = test_psi_ - test_last_psi_;
  a.rate_psi_min     = a.drop_psi * 60 / static_cast<float>(test_dur_);
  a.baseline_psi_min = baseline_;
  a.exceeded         = std::isnan(baseline_) ? -1 : exceeded_ ? 1 : 0;
  dirty_             = true;
}

void Monitor::endTest(clock::Now now, Test next) {
  if (test_ == Test::Running) {
    report(now);
    LOG_I(kTag, "away test ended dur_s=%u drop=%.2f psi", static_cast<unsigned>(test_dur_),
          static_cast<double>(test_psi_ - test_last_psi_));
    if (std::isnan(baseline_) && !unread_ && test_dur_ >= kTestMinS && test_last_psi_ >= kFloorPsi) {
      baseline_                   = std::max(0.0f, view_.away.rate_psi_min);
      view_.away.baseline_psi_min = baseline_;
      view_.away.exceeded         = 0;
      drop_baseline_              = false;
      urgent_                     = true;
      LOG_I(kTag, "away baseline=%.4f psi/min", static_cast<double>(baseline_));
    }
  }
  test_     = next;
  test_gap_ = false;
}

void Monitor::tickTest(const Inputs& in, clock::Now now) {
  const pressure::Channel& p1 = in.pressure.p[0];
  if (!in.system_off) {
    endTest(now, Test::Idle);
    exceeded_ = false;
  } else if (test_ == Test::Done) {
    // One per shutdown.
  } else if (in.pump_on == 1) {
    endTest(now, Test::Idle);
  } else if (in.pump_on < 0 || !known(p1)) {
    if (test_ == Test::Settling) test_ = Test::Idle;
    if (test_ == Test::Running && !test_gap_) {
      test_gap_       = true;
      test_gap_since_ = now.mono_s;
    }
    if (test_gap_ && now.mono_s - test_gap_since_ > kGapS) endTest(now, Test::Idle);
  } else {
    const float psi = p1.mean;
    if (test_gap_ && std::fabs(psi - test_last_psi_) > kGapStepPsi) endTest(now, Test::Idle);
    test_gap_ = false;
    switch (test_) {
      case Test::Idle:
        if (in.away && psi >= kFloorPsi) {
          test_         = Test::Settling;
          settle_since_ = now.mono_s;
        }
        break;
      case Test::Settling:
        if (now.mono_s - settle_since_ < kSettleS) break;
        test_       = Test::Running;
        exceeded_   = false;
        test_start_ = step_s_ = now.mono_s;
        test_dur_             = 0;
        test_unix_            = now.unix_s;
        test_psi_ = test_last_psi_ = psi;
        LOG_I(kTag, "away test started p1=%.2f psi", static_cast<double>(psi));
        break;
      case Test::Running: {
        test_dur_      = now.mono_s - test_start_;
        test_last_psi_ = psi;
        const bool over =
            counts() && test_psi_ - psi > baseline_ * static_cast<float>(test_dur_) / 60 + kMarginPsi;
        const bool news = over && !exceeded_;  // stays for the rest of the test
        exceeded_       = exceeded_ || over;
        if (news || now.mono_s - step_s_ >= kStepS) {
          step_s_ = now.mono_s;
          report(now);
        }
        if (psi < kFloorPsi || test_dur_ >= kTestMaxS) endTest(now, Test::Done);
        break;
      }
      case Test::Done: break;
    }
  }
  char reason[alerts::kReasonCap] = "";
  if (exceeded_ && !away_alert_) {
    std::snprintf(reason, sizeof reason, "Down %.1f psi in %u min with the system off",
                  static_cast<double>(test_psi_ - test_last_psi_),
                  static_cast<unsigned>(test_dur_ / 60));
  }
  alert(AlertId::AwayDecay, &away_alert_, exceeded_, reason, now);
}

// --- features ---------------------------------------------------------------------------

void Monitor::featureOff(clock::Now now) {
  const bool droplet = measures(Feature::Droplet), pressure = measures(Feature::Pressure);
  if (!droplet) {
    dropDraw();
    hydrant_ = false;
    tickHydrant(now);
  }
  if (!droplet || !pressure) {
    dropDecay();
    decaying_ = false;
  }
  if (!pressure) {
    endTest(now, Test::Idle);
    exceeded_ = false;
  }
  alert(AlertId::UnmeteredDraw, &draw_alert_, draw_alert_, "", now);
  alert(AlertId::PressureDecay, &decay_alert_, decay_alert_, "", now);
  alert(AlertId::AwayDecay, &away_alert_, away_alert_, "", now);
}

void Monitor::stop(clock::Now now) {
  featureOff(now);
  if (dirty_) commit(now);
  started_ = false;
}

// --- flash ------------------------------------------------------------------------------

void Monitor::begin(clock::Now now) {
  last_commit_s_ = last_read_s_ = now.mono_s;
  load();
}

// Takes from the record what hasn't been measured since boot.
bool Monitor::load() {
  uint8_t buf[kLen];
  size_t  len = 0;
  unread_     = false;
  if (!be_.read(kKey, buf, sizeof buf, &len)) {
    if (len == 0) return true;
    if (len == storage::Backend::kReadError) {
      LOG_E(kTag, "record unreadable: trying again");
      unread_ = true;
      return false;
    }
  }
  const uint8_t* p = buf + kLen - 4;
  if (len != kLen || std::memcmp(buf, kMagic, 4) != 0 || buf[4] != kVersion ||
      static_cast<uint32_t>(get(p, 4)) != storage::crc32(buf, kLen - 4)) {
    LOG_E(kTag, "record corrupt len=%u: no away baseline", static_cast<unsigned>(len));
    return true;
  }
  p = buf + 8;
  const float base = get_f(p);
  if (!drop_baseline_) baseline_ = base;
  if (!view_.away.have && buf[5] != 0) {
    AwayTest& a        = view_.away;
    a.have             = true;
    a.start_unix_s     = static_cast<int64_t>(get(p, 8));
    a.dur_s            = static_cast<int32_t>(static_cast<uint32_t>(get(p, 4)));
    a.drop_psi         = get_f(p);
    a.rate_psi_min     = get_f(p);
    a.baseline_psi_min = drop_baseline_ ? NAN : get_f(p);
    a.exceeded         = drop_baseline_ ? int8_t{-1} : static_cast<int8_t>(buf[6]);
  }
  drop_baseline_ = false;
  LOG_I(kTag, "loaded baseline=%.4f result=%d", static_cast<double>(baseline_), view_.away.have);
  return true;
}

bool Monitor::commit(clock::Now now) {
  last_commit_s_ = now.mono_s;  // a failure retries after the interval too
  urgent_        = false;
  if (unread_ && !load()) return false;  // never over a record that may be sound
  const AwayTest& a         = view_.away;
  uint8_t         buf[kLen] = {};
  uint8_t*        p         = buf;
  std::memcpy(p, kMagic, 4);
  p += 4;
  *p++ = kVersion;
  *p++ = a.have ? 1 : 0;
  *p++ = static_cast<uint8_t>(a.exceeded);
  *p++ = 0;
  put_f(p, baseline_);
  put(p, static_cast<uint64_t>(a.start_unix_s), 8);
  put(p, static_cast<uint32_t>(a.dur_s), 4);
  for (float f : {a.drop_psi, a.rate_psi_min, a.baseline_psi_min}) put_f(p, f);
  put(p, storage::crc32(buf, kLen - 4), 4);
  if (!be_.write(kKey, buf, sizeof buf)) {
    LOG_E(kTag, "write failed");
    return false;
  }
  dirty_ = false;
  ++commits_;
  return true;
}

bool Monitor::flush(clock::Now now) {
  report(now);
  return !dirty_ || commit(now);
}

bool Monitor::resetBaseline(clock::Now now) {
  baseline_                   = NAN;
  drop_baseline_              = unread_;
  view_.away.baseline_psi_min = NAN;
  view_.away.exceeded         = -1;
  exceeded_                   = false;
  dirty_                      = true;
  alert(AlertId::AwayDecay, &away_alert_, false, "", now);
  LOG_I(kTag, "away baseline reset");
  return commit(now);
}

bool Monitor::forget(clock::Now now) {
  unread_    = false;  // whatever it holds goes too
  test_      = Test::Idle;
  test_gap_  = false;
  view_.away = AwayTest{};
  return resetBaseline(now);
}

// --- console ----------------------------------------------------------------------------

bool show(const View& v, size_t i, char* out, size_t cap) {
  auto tri = [](int8_t x) { return x < 0 ? "unknown" : x ? "yes" : "no"; };
  auto d   = [](float f) { return static_cast<double>(f); };
  const AwayTest& a = v.away;
  switch (i) {
    case 0:
      std::snprintf(out, cap, "unmetered=%s s=%d hydrant=%s expires_s=%d", tri(v.unmetered_draw),
                    static_cast<int>(v.unmetered_draw_s), tri(v.hydrant),
                    static_cast<int>(v.hydrant_expires_s));
      return true;
    case 1:
      if (std::isnan(v.decay_psi_min)) {
        std::snprintf(out, cap, "decay=unknown");
      } else {
        std::snprintf(out, cap, "decay=%.3f psi/min", d(v.decay_psi_min));
      }
      return true;
    case 2:
      if (!a.have) {
        std::snprintf(out, cap, "away test: none yet");
      } else {
        std::snprintf(out, cap, "away test: dur_s=%d drop=%.2f psi rate=%.4f baseline=%.4f psi/min over=%s",
                      static_cast<int>(a.dur_s), d(a.drop_psi), d(a.rate_psi_min),
                      d(a.baseline_psi_min), tri(a.exceeded));
      }
      return true;
    default: return false;
  }
}

}  // namespace aqualink::leaks

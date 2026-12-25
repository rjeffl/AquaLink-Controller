// SPDX-License-Identifier: MIT
//
// Pump current, cycles and start transients (FR-WP1 to FR-WP11). Task FW-14. Arduino-free.
//
// "pump" layout, little-endian: magic "AQPU" | version u8 | starts learned u8 | currents learned u8 |
// trend count u8 | run ms u64 | starts u32 | local day i32 | starts that day u32 | sums over the
// learned cycles, f32: surge peak A, surge ms, steady A, steady deviation A | the
// gain those currents are in, V per A f32 | trend 20 x surge ms u16, oldest first | CRC-32 u32 over everything before it.
// Version 1, from before `pump_trend_n`, is the same with 10 in the trend. It's still read.

#include "sensors/pump.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "log/log.h"

namespace aqualink::pump {

using alerts::AlertId;
using alerts::Severity;
using config::Key;
using diagnostics::ShortCycle;
using diagnostics::StartFault;

namespace {

constexpr const char* kTag = "pump";

constexpr uint8_t kMagic[4] = {'A', 'Q', 'P', 'U'};
constexpr uint8_t kVersion  = 2;
constexpr size_t  record_len(size_t trend) { return 4 + 4 + 8 + 4 + 4 + 4 + 5 * 4 + 2 * trend + 4; }
constexpr size_t  kTrendV1  = 10;
constexpr size_t  kLen      = record_len(diagnostics::kTrendMax);

constexpr uint32_t kDifferMs      = 10000;
constexpr float    kRefTolerance  = 0.25f;   // the start's own reference against the cycle's mean

// US Eastern.
constexpr int32_t kStdOffsetS = -5 * 3600;
constexpr int32_t kDstS       = 3600;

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

int64_t floor_div(int64_t a, int64_t b) { return a / b - (a % b < 0 ? 1 : 0); }

// The nth Sunday of a month as days since 1970. Day 0 was a Thursday.
int64_t nth_sunday(int year, int month, int nth) {
  const int64_t first = floor_div(clock::unix_from_utc(year, month, 1, 0, 0, 0), 86400);
  const int64_t dow   = ((first + 4) % 7 + 7) % 7;  // 0 = Sunday
  return first + (7 - dow) % 7 + 7 * (nth - 1);
}

int32_t to_i32(uint32_t v) { return static_cast<int32_t>(std::min<uint32_t>(v, INT32_MAX)); }

const char* text(StartFault f) {
  switch (f) {
    case StartFault::NeverSettled: return "Start current never settled";
    case StartFault::Repeated:     return "Repeated surge in one start";
    case StartFault::Slow:         return "Start surge longer than normal";
    case StartFault::Trend:        return "Start surge getting longer";
    case StartFault::None:         break;
  }
  return "";
}

}  // namespace

const char* wire(Source s) { return s == Source::Ct ? "ct" : "di4"; }

int32_t local_day(int64_t unix_s, uint32_t* since_midnight_s) {
  const int64_t std_s = unix_s + kStdOffsetS;
  int           year  = 1970 + static_cast<int>(std_s / 31556952);  // may be one off at New Year
  if (std_s < clock::unix_from_utc(year, 1, 1, 0, 0, 0)) --year;
  if (std_s >= clock::unix_from_utc(year + 1, 1, 1, 0, 0, 0)) ++year;
  // From 02:00 standard on the second Sunday of March to 01:00 standard on the first of November.
  const bool    dst   = std_s >= nth_sunday(year, 3, 2) * 86400 + 2 * 3600 &&
                        std_s < nth_sunday(year, 11, 1) * 86400 + 3600;
  const int64_t local = std_s + (dst ? kDstS : 0);
  const int64_t day   = floor_div(local, 86400);
  *since_midnight_s   = static_cast<uint32_t>(local - day * 86400);
  return static_cast<int32_t>(day);
}

void Monitor::syncGain() {
  const float g = cfg_.ctGain();
  if (g == gain_) return;
  const float k = gain_ / g;
  gain_         = g;
  sum_peak_ *= k;
  sum_steady_ *= k;
  sum_dev_ *= k;
  lost();
  view_.last_start = Start{};
  view_.last_cycle = Cycle{};
  profile_         = false;
  verdict_new_     = false;
  dirty_ = urgent_ = true;
  LOG_I(kTag, "gain=%.4f V/A: baselines rescaled", static_cast<double>(g));
}

bool Monitor::commissioned() const { return cfg_.isSet(Key::PumpOnA) && cfg_.isSet(Key::PumpOffA); }

// --- samples ----------------------------------------------------------------------------

void Monitor::lost() {
  amps_      = NAN;
  have_last_ = false;
  state_     = State::Unknown;
  pend_hi_ = pend_lo_ = false;
  over_.pending = low_.pending = false;
}

void Monitor::sample(const analog::Frame& f) {
  if (fe_.status() != analog::Status::Ok) {
    lost();
    return;
  }
  syncGain();
  // The frame's own time: FrontEnd's doesn't go back for one that waited in the queue.
  const uint64_t fe_t = fe_.timeMs();
  uint64_t       t    = fe_t + static_cast<int32_t>(f.t_ms - static_cast<uint32_t>(fe_t));
  if (have_last_ && t < last_t_) t = last_t_;
  const uint32_t dt = have_last_ ? static_cast<uint32_t>(t - last_t_) : 0;
  const float    a  = f.mv[kAiCt] / 1000.0f / gain_;
  source_    = Source::Ct;
  amps_      = a;
  last_t_    = t;
  have_last_ = true;
  if (!commissioned()) {
    state_   = State::Unknown;
    pend_hi_ = pend_lo_ = false;
    return;
  }

  const bool hi = a >= cfg_.real(Key::PumpOnA);
  const bool lo = a < cfg_.real(Key::PumpOffA);
  if (state_ == State::On) {
    hour_.at(t).seen_ms += dt;
    day_.at(t).seen_ms += dt;
    runSample(t, dt, a);
    return;
  }

  if (!hi) {
    pend_hi_ = false;
  } else if (!pend_hi_) {
    pend_hi_  = true;
    hi_since_ = t;
    beginRun(t, state_ == State::Unknown);
  }
  if (state_ == State::Off) {
    hour_.at(t).seen_ms += dt;
    day_.at(t).seen_ms += dt;
  }
  if (pend_hi_) {
    capture(t, t == hi_since_ ? 0 : dt, a);
    if (t - hi_since_ >= kOnMs) confirmStart(t);
    return;
  }
  if (state_ == State::Off || ct_bad_) return;
  if (!lo) {
    pend_lo_ = false;
    return;
  }
  if (!pend_lo_) lo_since_ = t;
  pend_lo_ = true;
  if (t - lo_since_ < kOffMs) return;
  state_   = State::Off;
  pend_lo_ = false;
  clearRunFlags();
}

void Monitor::beginRun(uint64_t t, bool partial) {
  run_         = Run{};
  run_.start   = t;
  run_.win_ms  = 1000 * cfg_.u32(Key::PumpStartWindowS);
  run_.partial = partial;
  cap_n_       = 0;
  profile_     = false;
  tail_n_      = 0;
}

void Monitor::confirmStart(uint64_t t) {
  ct_bad_  = false;  // current is what a dead CT can't show
  state_   = State::On;
  pend_hi_ = pend_lo_ = false;
  plaus_.reset();
  addRun(t, t - run_.start);
  if (run_.partial) return;
  run_.p1_start = p1_;
  ++starts_total_;
  ++new_starts_;
  ++hour_.at(t).starts;
  ++day_.at(t).starts;
}

void Monitor::addRun(uint64_t t, uint64_t ms) {
  if (ms == 0) return;
  run_ms_total_ += ms;
  hour_.at(t).run_ms += static_cast<uint32_t>(ms);
  day_.at(t).run_ms += static_cast<uint32_t>(ms);
  dirty_ = true;
}

void Monitor::capture(uint64_t t, uint32_t dt, float a) {
  if (run_.partial || t - run_.start >= run_.win_ms) return;
  if (dt > kStartGapMs || cap_n_ == kCapN) {
    run_.gap = true;
    return;
  }
  cap_[cap_n_++] = {static_cast<uint16_t>(t - run_.start),
                    static_cast<uint16_t>(std::min(a * 100.0f + 0.5f, 65535.0f))};
  run_.peak      = std::max(run_.peak, a);
}

void Monitor::runSample(uint64_t t, uint32_t dt, float a) {
  const bool     lo   = a < cfg_.real(Key::PumpOffA);
  const uint32_t into = static_cast<uint32_t>(std::min<uint64_t>(t - run_.start, UINT32_MAX));
  const bool     past = into >= run_.win_ms;
  // The first sample past the window shows a gap at its end too.
  if (past && into - dt < run_.win_ms && dt > kStartGapMs) run_.gap = true;
  capture(t, dt, a);

  if (lo) {
    if (!pend_lo_) {
      pend_lo_  = true;
      lo_since_ = t;
      held_ms_  = 0;
      addRun(t, dt);
    } else {
      held_ms_ += dt;
    }
  } else {
    addRun(t, dt + (pend_lo_ ? held_ms_ : 0));
    pend_lo_ = false;
  }
  if (past && !lo) {
    if (into < run_.win_ms + kSettleMs) {
      run_.settle_sum += a;
      ++run_.settle_n;
    }
    steady(t, a);
    const bool  known = currentLearned();
    const float base  = known ? baseSteady() : 0;
    const float over  = base * cfg_.real(Key::OverloadRatio) * (over_.on ? 0.95f : 1.0f);
    const float low   = base * cfg_.u32(Key::DryRunPct) / 100.0f * (low_.on ? 1.05f : 1.0f);
    over_.update(known && (a > over || a >= clipA()), t, kOverHoldMs, kOverHoldMs);
    low_.update(known && a < low, t, kDryHoldMs, kDryHoldMs);
    run_.alerted = run_.alerted || over_.on || low_.on;
  }
  if (!lo && into >= 1000ull * cfg_.u32(Key::MaxRunS)) long_ = run_.alerted = true;
  if (!run_.judged && into >= run_.win_ms + kSettleMs) judgeStart();
  if (pend_lo_ && t - lo_since_ >= kOffMs) endRun(t);
}

void Monitor::addSteady(float a) {
  ++run_.n;
  const double d = a - run_.mean;
  run_.mean += d / run_.n;
  run_.m2 += d * (a - run_.mean);
  run_.max     = std::max(run_.max, a);
  run_.clipped = run_.clipped || a >= clipA();
}

// Through a short queue, so that the samples of a stop never get in.
void Monitor::steady(uint64_t t, float a) {
  size_t out = 0;
  while (out < tail_n_ && (t - tail_[out].t >= kTailMs || tail_n_ - out == kTailN)) {
    addSteady(tail_[out++].a);
  }
  std::copy(tail_ + out, tail_ + tail_n_, tail_);
  tail_n_ -= out;
  tail_[tail_n_++] = {t, a};
}

void Monitor::judgeStart() {
  run_.judged = true;
  if (run_.partial) return;
  Start s;
  s.have = true;
  if (!run_.gap) {
    s.surge_peak_a       = run_.peak;
    s.surge_peak_clipped = run_.peak >= clipA();
    const bool stopped   = pend_lo_ && lo_since_ < run_.start + run_.win_ms;
    if (currentLearned()) {
      run_.ref = baseSteady();
    } else if (run_.settle_n >= kSettleMinN) {
      run_.ref = run_.settle_sum / run_.settle_n;
    }
    if (!stopped && std::isfinite(run_.ref)) {
      const diagnostics::Envelope e =
          diagnostics::envelope(cap_, cap_n_, run_.win_ms, run_.ref * cfg_.real(Key::SurgeEndRatio));
      s.surge_ms = e.surge_ms;
      s.surges   = e.surges;
      trend_.add(static_cast<uint32_t>(e.surge_ms));
      const float base = startLearned() ? sum_ms_ / kLearnN : -1.0f;
      verdict_     = diagnostics::start_fault(e, base, cfg_.real(Key::PumpStartMargin),
                                              trend_.rising(cfg_.u32(Key::PumpTrendN)));
      verdict_new_ = true;
      run_.clean   = verdict_ == StartFault::None;
    }
  }
  view_.last_start = s;
  profile_         = !run_.gap;
}

void Monitor::endRun(uint64_t t) {
  if (!run_.judged) judgeStart();
  if (!run_.partial) {
    const uint32_t ms = static_cast<uint32_t>(std::min<uint64_t>(lo_since_ - run_.start, UINT32_MAX));
    Cycle          c;
    c.have  = true;
    c.run_s = static_cast<int32_t>((static_cast<uint64_t>(ms) + 500) / 1000);
    if (have_wall_) c.start_unix_s = (wall_ms_ + static_cast<int64_t>(run_.start)) / 1000;
    if (run_.n > 0) {
      c.steady_a     = static_cast<float>(run_.mean);
      c.steady_dev_a = static_cast<float>(std::sqrt(run_.m2 / run_.n));
      c.steady_max_a = run_.max;
    }
    c.p1_start_psi = run_.p1_start;
    c.p1_end_psi   = p1_;
    if (ms > 0) c.rise_psi_s = (c.p1_end_psi - c.p1_start_psi) * 1000.0f / static_cast<float>(ms);
    view_.last_cycle = c;
    for (Slot* s : {&hour_.at(t), &day_.at(t)}) {
      ++s->cycles;
      s->cycle_ms += ms;
    }
    learn();
  }
  state_   = State::Off;
  pend_lo_ = false;
  clearRunFlags();
}

// The pump is off, so nothing is wrong with a run.
void Monitor::clearRunFlags() {
  over_ = low_ = diagnostics::Hold{};
  long_        = false;
}

void Monitor::learn() {
  if (!run_.clean || run_.clipped || run_.alerted || run_.n < kMinSteadyN) return;
  const float mean = static_cast<float>(run_.mean);
  // A start still settling after its window has judged itself by its own surge.
  if (std::fabs(run_.ref - mean) > kRefTolerance * mean) return;
  const bool had = startLearned() && currentLearned();
  if (!startLearned()) {
    sum_peak_ += view_.last_start.surge_peak_a;
    sum_ms_ += static_cast<float>(view_.last_start.surge_ms);
    ++n_start_;
  }
  if (!currentLearned()) {
    sum_steady_ += mean;
    sum_dev_ += view_.last_cycle.steady_dev_a;
    ++n_current_;
  }
  if (had) return;
  dirty_ = true;
  if (startLearned() && currentLearned()) {
    urgent_ = true;
    LOG_I(kTag, "baseline learned steady=%.2f surge_ms=%.0f", static_cast<double>(baseSteady()),
          static_cast<double>(sum_ms_ / kLearnN));
  }
}

// --- logic tick -------------------------------------------------------------------------

void Monitor::tickDay(clock::Now now) {
  if (now.unix_s == 0) {
    if (new_starts_ != 0 && undated_ == 0) undated_since_ = now.mono_s;
    undated_ += new_starts_;
    new_starts_ = 0;
    return;
  }
  uint32_t      since = 0;
  const int32_t day   = local_day(now.unix_s, &since);
  // One day back is a clock corrected across midnight: that day has had its turn.
  if (day > today_day_ || day < today_day_ - 1) {
    today_day_ = day;
    today_     = 0;
  }
  if (undated_ != 0 && now.mono_s - undated_since_ <= since) today_ += undated_;
  today_ += new_starts_;
  undated_ = new_starts_ = 0;
}

void Monitor::tickCt(const Inputs& in, uint64_t t, clock::Now now) {
  if (!ct_bad_ && state_ == State::Off && !pend_hi_ && std::isfinite(in.p1_psi)) {
    if (plaus_.update(t, in.p1_psi, cfg_.real(Key::CtPlausRisePsi), cfg_.u32(Key::CtPlausWindowS))) {
      ct_bad_ = true;
      lost();
    }
  } else {
    if (!ct_bad_) plaus_.reset();
  }
  // The registry dropped it while `pressure` was off: say it again.
  const bool again = in.pressure && !pressure_;
  pressure_        = in.pressure;
  if (ct_bad_ && (!ct_alert_ || again)) {
    char why[alerts::kReasonCap];
    std::snprintf(why, sizeof why, "P1 rose %.0f psi with no pump current. Check the CT",
                  static_cast<double>(plaus_.rise()));
    alerts_.raise(AlertId::CtFault, Severity::Alarm, why, now);
  } else if (!ct_bad_ && ct_alert_) {
    alerts_.resolve(AlertId::CtFault, now);
    plaus_.reset();
  }
  ct_alert_ = ct_bad_;
}

void Monitor::tickAlerts(uint64_t t, clock::Now now) {
  char why[alerts::kReasonCap];
  if (verdict_new_) {
    verdict_new_   = false;
    const bool bad = verdict_ != StartFault::None;
    if (bad) {
      const Start& s = view_.last_start;
      std::snprintf(why, sizeof why, "%s: %d ms, %d surges", text(verdict_),
                    static_cast<int>(s.surge_ms), static_cast<int>(s.surges));
      alerts_.raise(AlertId::PumpStartDegraded, Severity::Warning, why, now);
    } else if (start_alert_) {
      alerts_.resolve(AlertId::PumpStartDegraded, now);
    }
    start_alert_ = bad;
  }
  if (state_ == State::Unknown) return;  // the rest stay as they were

  const Slot       h = hour_.sum(t);
  const ShortCycle k = diagnostics::short_cycle(h.starts, h.cycles, h.cycle_ms,
                                                cfg_.u32(Key::ShortCyclePerH),
                                                cfg_.u32(Key::ShortCycleMinS));
  if ((k != ShortCycle::None) != short_alert_) {
    short_alert_ = !short_alert_;
    if (short_alert_) {
      if (k == ShortCycle::Rate) {
        std::snprintf(why, sizeof why, "%u starts in the last hour", static_cast<unsigned>(h.starts));
      } else {
        std::snprintf(why, sizeof why, "Mean run %u s over the last hour",
                      static_cast<unsigned>(h.cycle_ms / h.cycles / 1000));
      }
      alerts_.raise(AlertId::PumpShortCycle, Severity::Warning, why, now);
    } else {
      alerts_.resolve(AlertId::PumpShortCycle, now);
    }
  }
  if ((long_ || low_.on) != dry_alert_) {
    dry_alert_ = !dry_alert_;
    if (dry_alert_) {
      if (low_.on) {
        std::snprintf(why, sizeof why, "Running at %.1f A, normally %.1f A",
                      static_cast<double>(amps_), static_cast<double>(baseSteady()));
      } else {
        std::snprintf(why, sizeof why, "Running for over %u s without reaching cutout",
                      static_cast<unsigned>(cfg_.u32(Key::MaxRunS)));
      }
      alerts_.raise(AlertId::PumpDryRun, Severity::Alarm, why, now);
    } else {
      alerts_.resolve(AlertId::PumpDryRun, now);
    }
  }
  if (over_.on != over_alert_) {
    over_alert_ = over_.on;
    if (over_alert_) {
      std::snprintf(why, sizeof why, "%.1f A, normally %.1f A", static_cast<double>(amps_),
                    static_cast<double>(baseSteady()));
      alerts_.raise(AlertId::PumpOverload, Severity::Alarm, why, now);
    } else {
      alerts_.resolve(AlertId::PumpOverload, now);
    }
  }
}

// FR-WP2: the Hawkeye against the CT, for the log. HA has both on state/pump.
void Monitor::crossCheck(int8_t di4, uint64_t t) {
  const bool differ = state_ != State::Unknown && di4 >= 0 && (di4 == 1) != (state_ == State::On);
  if (differ && !differs_) differs_since_ = t;
  if (!differ) differ_logged_ = false;
  differs_ = differ;
  if (!differ || differ_logged_ || t - differs_since_ < kDifferMs) return;
  differ_logged_ = true;
  LOG_W(kTag, "DI 4 and the CT disagree di4=%d ct=%d", di4, state_ == State::On);
}

void Monitor::buildView(uint64_t t, clock::Now now) {
  const Start start = view_.last_start;
  const Cycle cycle = view_.last_cycle;
  view_             = View{};
  View& v           = view_;
  v.last_start      = start;
  v.last_cycle      = cycle;
  v.source          = source_;
  if (ct_bad_) {
    v.ct_valid = 0;
  } else if (have_last_) {
    v.ct_valid  = 1;
    v.current_a = amps_;
    if (state_ != State::Unknown) v.running = state_ == State::On;
  }
  if (!commissioned()) return;

  if (now.unix_s != 0 && !unread_) v.cycles_today = to_i32(today_);
  const Slot h = hour_.sum(t), d = day_.sum(t);
  if (h.seen_ms >= kHourSeenMs) v.cycles_per_h = h.starts;
  if (d.seen_ms >= kDaySeenMs) {
    v.duty_pct = std::min(100.0f, 100.0f * static_cast<float>(d.run_ms) / static_cast<float>(d.seen_ms));
  }
  if (d.cycles > 0) v.mean_cycle_s = to_i32((d.cycle_ms / d.cycles + 500) / 1000);
  if (unread_) return;
  v.run_h_total             = static_cast<double>(run_ms_total_) / 3600000.0;
  v.starts_total            = to_i32(starts_total_);
  v.baseline.cycles_learned = std::min(n_start_, n_current_);
  if (startLearned()) {
    v.baseline.surge_peak_a = sum_peak_ / kLearnN;
    v.baseline.surge_ms     = static_cast<int32_t>(std::lround(sum_ms_ / kLearnN));
  }
  if (currentLearned()) {
    v.baseline.steady_a     = baseSteady();
    v.baseline.steady_dev_a = sum_dev_ / kLearnN;
  }
}

void Monitor::tick(const Inputs& in, clock::Now now) {
  syncGain();
  if (fe_.status() != analog::Status::Ok) lost();
  const uint64_t t = fe_.timeMs();
  have_wall_       = now.unix_s != 0;
  wall_ms_         = now.unix_s * 1000 - static_cast<int64_t>(t);
  p1_              = in.p1_psi;
  tickDay(now);
  tickCt(in, t, now);
  tickAlerts(t, now);
  crossCheck(in.di4, t);
  if (unread_ && now.mono_s - last_read_s_ >= kReadRetryS) {
    last_read_s_ = now.mono_s;
    load();
  }
  if (dirty_ && (urgent_ || now.mono_s - last_commit_s_ >= kCommitIntervalS)) commit(now);
  buildView(t, now);
}

void Monitor::stop(clock::Now now) {
  tickDay(now);  // starts not yet given a day
  if (start_alert_) alerts_.resolve(AlertId::PumpStartDegraded, now);
  if (short_alert_) alerts_.resolve(AlertId::PumpShortCycle, now);
  if (dry_alert_) alerts_.resolve(AlertId::PumpDryRun, now);
  if (over_alert_) alerts_.resolve(AlertId::PumpOverload, now);
  if (ct_alert_) alerts_.resolve(AlertId::CtFault, now);
  start_alert_ = short_alert_ = dry_alert_ = over_alert_ = ct_alert_ = false;
  lost();
  clearRunFlags();
  plaus_.reset();
  source_ = Source::Di4;
  ct_bad_ = verdict_new_ = pressure_ = false;
  differs_ = differ_logged_ = false;
  hour_.clear();
  day_.clear();
  p1_      = NAN;
  view_    = View{};
  profile_ = false;
}

// --- flash ------------------------------------------------------------------------------

void Monitor::begin(clock::Now now) {
  last_commit_s_ = last_read_s_ = now.mono_s;
  gain_          = cfg_.ctGain();
  run_ms_total_  = 0;
  starts_total_ = today_ = 0;
  today_day_ = 0;
  n_start_ = n_current_ = 0;
  sum_peak_ = sum_ms_ = sum_steady_ = sum_dev_ = 0;
  trend_.clear();
  load();
}

// Adds the record to what's been counted since boot, which is nothing the first time.
bool Monitor::load() {
  uint8_t buf[kLen] = {};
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
  const size_t   trend = buf[4] == 1 ? kTrendV1 : diagnostics::kTrendMax;
  const uint8_t* p     = buf + record_len(trend) - 4;
  if (len != record_len(trend) || std::memcmp(buf, kMagic, 4) != 0 || buf[4] < 1 ||
      buf[4] > kVersion || buf[5] > kLearnN || buf[6] > kLearnN || buf[7] > trend ||
      static_cast<uint32_t>(get(p, 4)) != storage::crc32(buf, len - 4)) {
    LOG_E(kTag, "record corrupt len=%u: counting from 0", static_cast<unsigned>(len));
    return true;
  }
  p = buf + 8;
  run_ms_total_ += get(p, 8);
  starts_total_ += static_cast<uint32_t>(get(p, 4));
  const int32_t  day   = static_cast<int32_t>(static_cast<uint32_t>(get(p, 4)));
  const uint32_t today = static_cast<uint32_t>(get(p, 4));
  if (today_day_ == 0) today_day_ = day;
  if (today_day_ == day) today_ += today;
  const float peak = get_f(p), ms = get_f(p), steady = get_f(p), dev = get_f(p);
  const float was = get_f(p);
  const float k   = config::valid_ct_gain(was) ? was / gain_ : 1.0f;
  if (k != 1.0f) dirty_ = true;
  if (!drop_start_ && buf[5] >= n_start_) {
    n_start_  = buf[5];
    sum_peak_ = peak * k;
    sum_ms_   = ms;
  }
  if (!drop_current_ && buf[6] >= n_current_) {
    n_current_  = buf[6];
    sum_steady_ = steady * k;
    sum_dev_    = dev * k;
  }
  if (!drop_start_) {
    diagnostics::Trend all;
    for (size_t i = 0; i < buf[7]; ++i) all.add(static_cast<uint32_t>(get(p, 2)));
    for (size_t i = 0; i < trend_.size(); ++i) all.add(trend_.at(i));
    trend_ = all;
  }
  drop_start_ = drop_current_ = false;
  LOG_I(kTag, "loaded starts=%u learned=%u/%u", static_cast<unsigned>(starts_total_), n_start_,
        n_current_);
  return true;
}

bool Monitor::commit(clock::Now now) {
  last_commit_s_ = now.mono_s;  // a failure retries after the interval too
  urgent_        = false;
  if (unread_ && !load()) return false;  // never over a record that may be sound
  uint8_t  buf[kLen] = {};
  uint8_t* p         = buf;
  std::memcpy(p, kMagic, 4);
  p += 4;
  *p++ = kVersion;
  *p++ = n_start_;
  *p++ = n_current_;
  *p++ = static_cast<uint8_t>(trend_.size());
  put(p, run_ms_total_, 8);
  put(p, starts_total_, 4);
  put(p, static_cast<uint32_t>(today_day_), 4);
  put(p, today_, 4);
  for (float f : {sum_peak_, sum_ms_, sum_steady_, sum_dev_, gain_}) put_f(p, f);
  for (size_t i = 0; i < trend_.size(); ++i) put(p, trend_.at(i), 2);
  p = buf + kLen - 4;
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
  tickDay(now);  // starts not yet given a day
  return !dirty_ || commit(now);
}

void Monitor::dropStart() {
  n_start_  = 0;
  sum_peak_ = sum_ms_ = 0;
  trend_.clear();
  drop_start_ = unread_;
  run_.clean  = false;  // the run in progress doesn't count towards it
  dirty_      = true;
}

void Monitor::dropCurrent() {
  n_current_  = 0;
  sum_steady_ = sum_dev_ = 0;
  drop_current_ = unread_;
  run_.clean    = false;
  dirty_        = true;
}

bool Monitor::resetStart(clock::Now now) {
  dropStart();
  LOG_I(kTag, "start baseline reset");
  return commit(now);
}

bool Monitor::resetCurrent(clock::Now now) {
  dropCurrent();
  LOG_I(kTag, "current baseline reset");
  return commit(now);
}

bool Monitor::forget(clock::Now now) {
  unread_ = false;  // whatever it holds goes too
  dropStart();
  dropCurrent();
  run_ms_total_ = 0;
  starts_total_ = today_ = undated_ = new_starts_ = 0;
  hour_.clear();
  day_.clear();
  run_.partial     = true;  // and the run in progress isn't a cycle
  view_.last_start = Start{};
  view_.last_cycle = Cycle{};
  profile_         = false;
  return commit(now);
}

// --- console ----------------------------------------------------------------------------

bool show(const View& v, size_t i, char* out, size_t cap) {
  auto tri = [](int8_t x) { return x < 0 ? "unknown" : x ? "yes" : "no"; };
  auto d   = [](float f) { return static_cast<double>(f); };
  switch (i) {
    case 0:
      std::snprintf(out, cap, "ct valid=%s running=%s current=%.2f A", tri(v.ct_valid),
                    tri(v.running), d(v.current_a));
      return true;
    case 1:
      std::snprintf(out, cap, "today=%d per_h=%.0f mean_s=%d duty=%.1f %% starts=%d run_h=%.2f",
                    static_cast<int>(v.cycles_today), d(v.cycles_per_h),
                    static_cast<int>(v.mean_cycle_s), d(v.duty_pct),
                    static_cast<int>(v.starts_total), v.run_h_total);
      return true;
    case 2:
      if (!v.last_start.have) {
        std::snprintf(out, cap, "last start: none seen");
      } else {
        std::snprintf(out, cap, "last start: peak=%.2f A%s surge_ms=%d surges=%d",
                      d(v.last_start.surge_peak_a), v.last_start.surge_peak_clipped ? " clipped" : "",
                      static_cast<int>(v.last_start.surge_ms), static_cast<int>(v.last_start.surges));
      }
      return true;
    case 3:
      if (!v.last_cycle.have) {
        std::snprintf(out, cap, "last cycle: none seen");
      } else {
        const Cycle& c = v.last_cycle;
        std::snprintf(out, cap, "last cycle: run_s=%d steady=%.2f A dev=%.3f max=%.2f p1=%.1f to %.1f",
                      static_cast<int>(c.run_s), d(c.steady_a), d(c.steady_dev_a), d(c.steady_max_a),
                      d(c.p1_start_psi), d(c.p1_end_psi));
      }
      return true;
    case 4:
      std::snprintf(out, cap, "baseline: learned=%d peak=%.2f A surge_ms=%d steady=%.2f A dev=%.3f",
                    static_cast<int>(v.baseline.cycles_learned), d(v.baseline.surge_peak_a),
                    static_cast<int>(v.baseline.surge_ms), d(v.baseline.steady_a),
                    d(v.baseline.steady_dev_a));
      return true;
    default: return false;
  }
}

}  // namespace aqualink::pump

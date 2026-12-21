// SPDX-License-Identifier: MIT
//
// The pressure pipeline (FR-P2 to FR-P9). Task FW-09. Arduino-free.
//
// "autozero" layout, little-endian: magic "AQAZ" | version u8 | count u8 | calibration CRC-32
// u32 | count x offset i16, milli-psi, oldest first | CRC-32 u32 over everything before it.
// An unreadable record, or one from another calibration, starts an empty history.

#include "sensors/pressure.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "comms/publish_gate.h"
#include "log/log.h"

namespace aqualink::pressure {

using alerts::AlertId;
using alerts::Severity;
using config::Key;

namespace {

constexpr const char* kTag = "press";

constexpr uint8_t kMagic[4] = {'A', 'Q', 'A', 'Z'};
constexpr uint8_t kVersion  = 1;
constexpr size_t  kHeadLen  = 4 + 1 + 1 + 4;
constexpr size_t  kMaxLen   = kHeadLen + 2 * kMaxZeros + 4;

constexpr size_t kP1 = 0;
constexpr size_t kP2 = 1;
constexpr size_t kDp = 2;
constexpr uint8_t kAi[config::kCalChannels] = {analog::kAiP1, analog::kAiP2};
constexpr AlertId kSensorAlert[config::kCalChannels] = {AlertId::PressureSensorP1,
                                                        AlertId::PressureSensorP2};

void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

// FR-P3 with ratio = norm_v / 5.
float nominal(float norm_v) { return 100.0f * (norm_v / 5.0f - 0.10f) / 0.80f; }

}  // namespace

const char* wire(Fault f) {
  switch (f) {
    case Fault::OpenOrShortLow: return "open_or_short_low";
    case Fault::ShortHigh:      return "short_high";
    case Fault::Rail:           return "rail";
    case Fault::Modbus:         return "modbus";
    case Fault::None:           break;
  }
  return "";
}

const char* wire(Low l) {
  switch (l) {
    case Low::Ok:      return "ok";
    case Low::Warning: return "warning";
    case Low::Alarm:   return "alarm";
    case Low::Tripped: return "tripped";
    case Low::Unknown: break;
  }
  return "";
}

float convert(const config::ChannelCal& cal, float norm_v) {
  if (cal.n == 0) return nominal(norm_v);
  if (cal.n == 1) return nominal(norm_v) + cal.pts[0].psi - nominal(cal.pts[0].volts);
  size_t i = 0;
  while (i + 2 < cal.n && norm_v > cal.pts[i + 1].volts) ++i;
  const config::CalPoint& a = cal.pts[i];
  const config::CalPoint& b = cal.pts[i + 1];
  return a.psi + (norm_v - a.volts) * (b.psi - a.psi) / (b.volts - a.volts);
}

// --- rolling statistics -----------------------------------------------------------------

void Pipeline::Window::setWidth(uint32_t window_ms) {
  const uint32_t step = window_ms / kBuckets;
  if (step == step_ms_) return;
  step_ms_ = step;
  for (size_t s = 0; s < 3; ++s) clear(s);
}

void Pipeline::Window::clear(size_t series) {
  for (Bucket& b : b_) b.s[series] = Series{};
  has_[series] = false;
}

void Pipeline::Window::add(size_t series, uint64_t t, float v) {
  const uint64_t slot = t / step_ms_;
  Bucket&        b    = b_[slot % kBuckets];
  if (b.slot != slot) {
    b      = Bucket{};
    b.slot = slot;
  }
  Series& s = b.s[series];
  if (s.n == 0) {
    s.min = s.max = v;
  } else {
    s.min = std::min(s.min, v);
    s.max = std::max(s.max, v);
  }
  s.t += static_cast<float>(t - slot * step_ms_) / 1000.0f;
  s.sum += v;
  ++s.n;
  if (!has_[series]) since_[series] = t;
  has_[series] = true;
}

Pipeline::Stats Pipeline::Window::stats(size_t series, uint64_t t) const {
  Stats          out{false, 0, 0, 0, NAN};
  const uint64_t cur = t / step_ms_;
  double         n = 0, st = 0, sy = 0, stt = 0, sty = 0;
  for (const Bucket& b : b_) {
    const Series& s = b.s[series];
    if (s.n == 0 || b.slot + kBuckets <= cur) continue;
    // Each bucket counts as its samples at their mean time and value.
    const double bt = (static_cast<double>(b.slot) - static_cast<double>(cur)) * step_ms_ / 1000.0 +
                      s.t / s.n;
    const double by = s.sum / s.n;
    n += s.n;
    st += s.n * bt;
    sy += s.n * by;
    stt += s.n * bt * bt;
    sty += s.n * bt * by;
    out.min = out.any ? std::min(out.min, s.min) : s.min;
    out.max = out.any ? std::max(out.max, s.max) : s.max;
    out.any = true;
  }
  if (!out.any) return out;
  out.mean = static_cast<float>(sy / n);
  if (t - since_[series] >= static_cast<uint64_t>(step_ms_) * kBuckets / 2) {
    const double den = n * stt - st * st;
    out.slope        = den > 1e-6 ? static_cast<float>((n * sty - st * sy) / den) : 0.0f;
  }
  return out;
}

// --- configuration and history ----------------------------------------------------------

uint32_t Pipeline::calPrint() const {
  uint8_t buf[config::kCalChannels * (1 + 8 * config::kCalMaxPoints)] = {};
  size_t  n = 0;
  for (size_t ch = 0; ch < config::kCalChannels; ++ch) {
    const config::ChannelCal& c = cfg_.calibration(ch);
    buf[n++] = c.n;
    for (size_t i = 0; i < c.n; ++i) {
      for (float v : {c.pts[i].volts, c.pts[i].psi}) {
        uint32_t u;
        std::memcpy(&u, &v, sizeof u);
        put32(buf + n, u);
        n += 4;
      }
    }
  }
  return storage::crc32(buf, n);
}

void Pipeline::begin(clock::Now now) {
  cfg_rev_       = cfg_.revision();
  cal_print_     = calPrint();
  last_commit_s_ = now.mono_s;
  n_zeros_       = 0;

  uint8_t buf[kMaxLen];
  size_t  len = 0;
  if (!be_.read(kKey, buf, sizeof buf, &len)) {
    if (len != 0) LOG_E(kTag, "auto-zero record unreadable len=%u", static_cast<unsigned>(len));
    return;
  }
  const size_t count = len >= kHeadLen + 4 ? buf[5] : 0;
  if (len != kHeadLen + 2 * count + 4 || count > kMaxZeros || std::memcmp(buf, kMagic, 4) != 0 ||
      buf[4] != kVersion || get32(buf + len - 4) != storage::crc32(buf, len - 4)) {
    LOG_E(kTag, "auto-zero record corrupt: history empty");
    return;
  }
  if (get32(buf + 6) != cal_print_) {
    LOG_W(kTag, "auto-zero history is from another calibration: cleared");
    return;
  }
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* p = buf + kHeadLen + 2 * i;
    zeros_[i]        = static_cast<int16_t>(p[0] | p[1] << 8);
  }
  n_zeros_ = count;
  LOG_I(kTag, "auto-zero loaded events=%u", static_cast<unsigned>(count));
}

bool Pipeline::commit(clock::Now now) {
  uint8_t buf[kMaxLen];
  std::memcpy(buf, kMagic, 4);
  buf[4] = kVersion;
  buf[5] = static_cast<uint8_t>(n_zeros_);
  put32(buf + 6, cal_print_);
  size_t n = kHeadLen;
  for (size_t i = 0; i < n_zeros_; ++i) {
    const uint16_t u = static_cast<uint16_t>(zeros_[i]);
    buf[n++]         = static_cast<uint8_t>(u);
    buf[n++]         = static_cast<uint8_t>(u >> 8);
  }
  put32(buf + n, storage::crc32(buf, n));
  last_commit_s_ = now.mono_s;  // a failure retries after the interval too
  urgent_        = false;
  if (!be_.write(kKey, buf, n + 4)) {
    LOG_E(kTag, "auto-zero write failed");
    return false;
  }
  dirty_ = false;
  ++commits_;
  return true;
}

bool Pipeline::forget(clock::Now now) {
  syncConfig();  // the calibration may have been cleared with it
  n_zeros_   = 0;
  zero_run_  = false;
  dirty_     = true;
  return commit(now);
}

bool Pipeline::flush(clock::Now now) { return !dirty_ || commit(now); }

// Median of the last p_autozero_n events, psi.
float Pipeline::offset() const {
  const size_t n = std::min<size_t>(n_zeros_, cfg_.u32(Key::PAutozeroN));
  if (n == 0) return 0;
  int16_t s[kMaxZeros];
  std::copy(zeros_ + n_zeros_ - n, zeros_ + n_zeros_, s);
  std::sort(s, s + n);
  return static_cast<float>(s[(n - 1) / 2] + s[n / 2]) / 2000.0f;
}

void Pipeline::syncConfig() {
  win_.setWidth(cfg_.u32(Key::PWindowS) * 1000);
  if (cfg_.revision() == cfg_rev_) return;
  cfg_rev_             = cfg_.revision();
  const uint32_t print = calPrint();
  if (print == cal_print_) return;
  cal_print_ = print;
  LOG_I(kTag, "calibration changed: auto-zero history cleared events=%u",
        static_cast<unsigned>(n_zeros_));
  n_zeros_ = 0;
  dirty_ = urgent_ = true;
  for (size_t s = 0; s < 3; ++s) win_.clear(s);
  steady_ = zero_run_ = false;
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    if (ch_[i].have) ch_[i].psi = convert(cfg_.calibration(i), ch_[i].norm_v);
  }
}

// --- samples ----------------------------------------------------------------------------

bool Pipeline::usable(size_t ch) const {
  return fe_.status() == analog::Status::Ok && ch_[ch].have && ch_[ch].fault == Fault::None;
}

// The channel's readings can't be joined to what comes next.
void Pipeline::drop(size_t ch) {
  ch_[ch].have = false;
  win_.clear(ch);
  win_.clear(kDp);
  steady_ = zero_run_ = false;
  if (ch == kP1) {
    want_      = level_;
    below_cut_ = false;
  }
}

// True if the reading can be used.
bool Pipeline::accept(Ch& c, float ratio, uint64_t t) {
  const Fault bad = ratio < kRatioLow    ? Fault::OpenOrShortLow
                    : ratio > kRatioHigh ? Fault::ShortHigh
                                         : Fault::None;
  c.ratio = ratio;
  if (bad != Fault::None) {
    if (!c.suspect) c.bad_since = t;
    c.suspect    = true;
    c.recovering = false;
    if (c.fault != Fault::None || t - c.bad_since > analog::kFaultMs) c.fault = bad;
    return false;
  }
  c.suspect = false;
  if (c.fault == Fault::None) return true;
  if (!c.recovering) c.good_since = t;
  c.recovering = true;
  if (t - c.good_since < analog::kRecoverMs) return false;
  c.fault      = Fault::None;
  c.recovering = false;
  return true;
}

void Pipeline::sample(const analog::Frame& f) {
  t_ = fe_.timeMs();
  syncConfig();
  if (fe_.status() != analog::Status::Ok) {
    for (size_t i = 0; i < config::kCalChannels; ++i) {
      drop(i);
      ch_[i].suspect = ch_[i].recovering = false;
    }
    return;
  }
  const float rail       = f.mv[analog::kAiRail];
  const bool  rail_fresh = f.fresh >> analog::kAiRail & 1;
  bool        ok[config::kCalChannels];
  bool        fresh[config::kCalChannels];
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    Ch& c = ch_[i];
    ok[i] = accept(c, f.mv[kAi[i]] / rail, t_);
    if (c.fault != Fault::None && c.have) drop(i);
    // The first reading after a gap is new here even if the register didn't change.
    fresh[i] = ok[i] && (!c.have || rail_fresh || (f.fresh >> kAi[i] & 1));
    if (!fresh[i]) continue;
    c.have   = true;
    c.norm_v = 5.0f * c.ratio;
    c.psi    = convert(cfg_.calibration(i), c.norm_v);
    win_.add(i, t_, c.psi);
  }
  if (ok[kP1] && ok[kP2]) {
    const bool any = fresh[kP1] || fresh[kP2];
    if (any) win_.add(kDp, t_, ch_[kP1].psi - ch_[kP2].psi);
    trackStable(t_, any);
  } else {
    steady_ = zero_run_ = false;
  }
  if (ok[kP1]) {
    trackLevel(t_);
  } else {
    want_      = level_;  // a reading held out restarts the timers
    below_cut_ = false;
  }
}

void Pipeline::trackStable(uint64_t t, bool fresh) {
  const float band = cfg_.real(Key::PStableBandPsi);
  bool        out  = !steady_;
  for (size_t i = 0; i < config::kCalChannels && !out; ++i) {
    lo_[i] = std::min(lo_[i], ch_[i].psi);
    hi_[i] = std::max(hi_[i], ch_[i].psi);
    out    = hi_[i] - lo_[i] > band;
  }
  if (out) {
    steady_       = true;
    stable_since_ = t;
    zero_run_     = false;
    for (size_t i = 0; i < config::kCalChannels; ++i) lo_[i] = hi_[i] = ch_[i].psi;
  }
  if (!quiet_) return;
  if (!zero_run_) {
    zero_run_   = true;
    zero_used_  = false;
    zero_since_ = t;
    zero_sum_   = 0;
    zero_n_     = 0;
    fresh       = true;
  }
  if (fresh && !zero_used_) {
    zero_sum_ += static_cast<double>(ch_[kP1].psi - ch_[kP2].psi);
    ++zero_n_;
  }
}

void Pipeline::trackLevel(uint64_t t) {
  const float psi = ch_[kP1].psi;
  const float w   = cfg_.real(Key::LpWarnPsi) + (level_ >= Low::Warning ? kHystPsi : 0);
  const float a   = cfg_.real(Key::LpAlarmPsi) + (level_ >= Low::Alarm ? kHystPsi : 0);
  const Low   l   = psi < a ? Low::Alarm : psi < w ? Low::Warning : Low::Ok;
  if (l != want_) {
    want_       = l;
    want_since_ = t;
  }
  if (want_ != level_ && t - want_since_ >= 1000ull * cfg_.u32(Key::LpHoldS)) level_ = want_;

  const bool below = psi < kCutoffPsi + (below_cut_ || tripped_ ? kHystPsi : 0);
  if (below && !below_cut_) cut_since_ = t;
  below_cut_ = below;
}

// --- logic tick -------------------------------------------------------------------------

void Pipeline::tickZero(const Inputs& in, clock::Now now) {
  const bool have_flow = in.droplet_fresh && std::isfinite(in.flow_gpm);
  const bool flowing   = have_flow && in.flow_gpm >= cfg_.real(Key::FlowDeadbandGpm);
  draw_                = in.pump == Pump::On || flowing;
  quiet_               = in.pump == Pump::Off && !flowing;
  if (have_flow && !flowing) {
    if (!droplet_idle_) droplet_idle_since_ = fe_.timeMs();
    droplet_idle_ = true;
  } else {
    droplet_idle_ = false;
  }
  if (!quiet_) zero_run_ = false;
  if (!zero_run_ || zero_used_ || fe_.status() != analog::Status::Ok) return;

  // With Droplet confirming no flow throughout, the dwell; otherwise the longer one.
  const uint64_t dwell = 1000ull * cfg_.u32(Key::PAutozeroDwellS);
  const uint64_t stale = std::max<uint64_t>(dwell, 1000ull * cfg_.u32(Key::PAutozeroStaleDwellS));
  const uint64_t seen  = std::max(zero_since_, droplet_idle_since_);
  const bool confirmed = droplet_idle_ && t_ >= seen && t_ - seen >= dwell;
  if (!confirmed && t_ - zero_since_ < stale) return;

  zero_used_     = true;
  const float dp = static_cast<float>(zero_sum_ / zero_n_);
  const float lp = cfg_.real(Key::LpAlarmPsi);
  if (std::fabs(dp) > cfg_.real(Key::PAutozeroMaxPsi) || ch_[kP1].psi < lp || ch_[kP2].psi < lp) {
    LOG_W(kTag, "auto-zero refused dp=%.2f p1=%.1f p2=%.1f", static_cast<double>(dp),
          static_cast<double>(ch_[kP1].psi), static_cast<double>(ch_[kP2].psi));
    return;
  }
  if (n_zeros_ == kMaxZeros) {
    std::copy(zeros_ + 1, zeros_ + kMaxZeros, zeros_);
    --n_zeros_;
  }
  zeros_[n_zeros_++] = static_cast<int16_t>(std::lround(dp * 1000.0f));
  ++zero_events_;
  dirty_  = true;
  urgent_ = urgent_ || n_zeros_ == 1;
  LOG_I(kTag, "auto-zero dp=%.3f offset=%.3f events=%u mono_s=%u", static_cast<double>(dp),
        static_cast<double>(offset()), static_cast<unsigned>(n_zeros_),
        static_cast<unsigned>(now.mono_s));
}

void Pipeline::tickTrip(const Inputs& in) {
  if (in.pump == Pump::On) {
    tripped_   = false;
    below_cut_ = false;  // the debounce runs from when the pump stops
    return;
  }
  if (!usable(kP1) || ch_[kP1].suspect) return;
  if (in.pump == Pump::Unknown) {
    if (!tripped_) below_cut_ = false;
    return;
  }
  if (!below_cut_) {
    // trackLevel() saw it above the cutoff, or hasn't run since a pump stop.
    if (ch_[kP1].psi >= kCutoffPsi + kHystPsi) tripped_ = false;
    return;
  }
  if (t_ - cut_since_ > 1000ull * cfg_.u32(Key::LpTripDebounceS)) tripped_ = true;
}

void Pipeline::tickAlerts(clock::Now now) {
  char why[alerts::kReasonCap];
  if (fe_.status() != analog::Status::Ok) return;  // unknown: every alert stays as it is
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    Ch&        c   = ch_[i];
    const bool bad = c.fault != Fault::None;
    if (bad == c.alerted) continue;
    c.alerted = bad;
    if (bad) {
      std::snprintf(why, sizeof why, "P%u %s, output %.1f %% of the rail",
                    static_cast<unsigned>(i + 1),
                    c.fault == Fault::ShortHigh ? "shorted high" : "open or shorted low",
                    static_cast<double>(100 * c.ratio));
      alerts_.raise(kSensorAlert[i], i == kP1 ? Severity::Alarm : Severity::Warning, why, now);
    } else {
      alerts_.resolve(kSensorAlert[i], now);
    }
  }
  if (!usable(kP1)) return;

  const double psi = static_cast<double>(ch_[kP1].psi);
  if (level_ != alerted_) {
    if (level_ == Low::Ok) {
      alerts_.resolve(AlertId::LowPressure, now);
    } else if (level_ > alerted_) {
      const bool alarm = level_ == Low::Alarm;
      std::snprintf(why, sizeof why, "P1 %.1f psi, below %.1f psi", psi,
                    cfg_.get(alarm ? Key::LpAlarmPsi : Key::LpWarnPsi));
      alerts_.raise(AlertId::LowPressure, alarm ? Severity::Alarm : Severity::Warning, why, now);
    }
    alerted_ = level_;
  }
  if (tripped_ != trip_alerted_) {
    trip_alerted_ = tripped_;
    if (tripped_) {
      std::snprintf(why, sizeof why, "P1 %.1f psi, pump off. Reset the pressure switch", psi);
      alerts_.raise(AlertId::PressureSwitchTripped, Severity::Alarm, why, now);
    } else {
      alerts_.resolve(AlertId::PressureSwitchTripped, now);
    }
  }
}

void Pipeline::tick(const Inputs& in, clock::Now now) {
  syncConfig();
  tickZero(in, now);
  tickTrip(in);
  tickAlerts(now);
  if (dirty_ && (urgent_ || now.mono_s - last_commit_s_ >= kCommitIntervalS)) commit(now);
}

void Pipeline::stop(clock::Now now) {
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    if (ch_[i].alerted) alerts_.resolve(kSensorAlert[i], now);
    ch_[i] = Ch{};
    drop(i);
  }
  if (alerted_ != Low::Ok) alerts_.resolve(AlertId::LowPressure, now);
  if (trip_alerted_) alerts_.resolve(AlertId::PressureSwitchTripped, now);
  level_ = want_ = alerted_ = Low::Ok;
  tripped_ = trip_alerted_ = false;
  quiet_ = draw_ = droplet_idle_ = false;
}

// --- view -------------------------------------------------------------------------------

View Pipeline::view() const {
  View                 v{};
  const analog::Status st = fe_.status();
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    Channel& o   = v.p[i];
    o.valid      = usable(i);
    o.fault      = st == analog::Status::CommLost  ? Fault::Modbus
                   : st == analog::Status::RailOut ? Fault::Rail
                                                   : ch_[i].fault;
    o.calibrated = cfg_.calibration(i).n > 0;
    if (!o.valid) continue;
    const Stats s = win_.stats(i, t_);
    o.psi    = ch_[i].psi;
    o.norm_v = ch_[i].norm_v;
    // No fresh sample in the whole window: the reading hasn't moved.
    o.mean  = s.any ? s.mean : o.psi;
    o.min   = s.any ? s.min : o.psi;
    o.max   = s.any ? s.max : o.psi;
    o.slope = s.slope;
  }
  v.have_offset = n_zeros_ > 0;
  v.dp_offset   = offset();
  v.offsets     = static_cast<uint16_t>(std::min<size_t>(n_zeros_, cfg_.u32(Key::PAutozeroN)));
  v.zero_events = zero_events_;
  v.dp_valid    = v.p[kP1].valid && v.p[kP2].valid;
  if (v.dp_valid) {
    const Stats s = win_.stats(kDp, t_);
    v.dp          = ch_[kP1].psi - ch_[kP2].psi - v.dp_offset;
    v.dp_mean     = s.any ? s.mean - v.dp_offset : v.dp;
  }
  v.rail_valid = fe_.haveRail();
  v.rail_v     = v.rail_valid ? fe_.railMv() / 1000.0f : 0;
  v.stable     = v.dp_valid && steady_ &&
             t_ - stable_since_ >= 1000ull * cfg_.u32(Key::PAutozeroDwellS);
  v.low  = !v.p[kP1].valid ? Low::Unknown : tripped_ ? Low::Tripped : level_;
  v.draw = draw_;
  return v;
}

bool PublishGate::due(const View& v, float deadband_psi, uint32_t now_ms, bool force) const {
  if (force || !have_) return true;
  const uint32_t since = now_ms - last_ms_;
  if (since >= comms::kHeartbeatMs) return true;
  if (since < comms::kMinIntervalMs) return false;
  if (v.draw && since >= 1000) return true;
  bool state = v.dp_valid != last_.dp_valid || v.rail_valid != last_.rail_valid ||
               v.stable != last_.stable || v.have_offset != last_.have_offset ||
               v.zero_events != last_.zero_events;
  bool moved = v.dp_valid && std::fabs(v.dp - last_.dp) >= deadband_psi;
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    const Channel& a = v.p[i];
    const Channel& b = last_.p[i];
    state = state || a.valid != b.valid || a.fault != b.fault || a.calibrated != b.calibrated;
    moved = moved || (a.valid && std::fabs(a.psi - b.psi) >= deadband_psi);
  }
  return state || (moved && !v.draw);
}

void PublishGate::sent(const View& v, uint32_t now_ms) {
  have_    = true;
  last_    = v;
  last_ms_ = now_ms;
}

}  // namespace aqualink::pressure

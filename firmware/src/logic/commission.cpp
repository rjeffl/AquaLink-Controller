// SPDX-License-Identifier: MIT
//
// The commissioning hooks (FR-C4). Task FW-17. Arduino-free. The header has the rules.

#include "logic/commission.h"

#include <algorithm>
#include <cstdio>

#include "log/log.h"

namespace aqualink::commission {

namespace {

constexpr const char* kTag = "commiss";

// Interval ends are seen at a logic tick, 0.5 s late at most. Real ones are 3 s or longer.
constexpr int32_t kSlackMs = 1500;

double d(float f) { return static_cast<double>(f); }

}  // namespace

const char* wire(Hook h) {
  switch (h) {
    case Hook::Pump:     return "pump";
    case Hook::Drawdown: return "drawdown";
    case Hook::Decay:    return "decay";
  }
  return "";
}

// --- drawdown ---------------------------------------------------------------------------

void Drawdown::start() {
  state_  = State::Waiting;
  note_   = "";
  was_on_ = -1;
  gal_ = last_gal_ = 0;
}

void Drawdown::cancel(const char* why) {
  if (state_ == State::Idle) return;
  spoil(why);
  state_ = State::Idle;
}

void Drawdown::spoil(const char* why) {
  if (state_ == State::Measuring || state_ == State::Closing) {
    LOG_W(kTag, "drawdown spoiled: %s", why);
  }
  note_  = why;
  state_ = State::Waiting;
  gal_ = last_gal_ = 0;
}

bool Drawdown::interval(const Inputs& in) {
  const droplet::Interval& iv = in.droplet.interval;
  if (iv.seq == seq_) return true;
  seq_               = iv.seq;
  const uint32_t dur = static_cast<uint32_t>(iv.dur_s * 1000);
  const uint32_t t0  = in.t_ms - dur;
  const int32_t  gap = static_cast<int32_t>(t0 - end_ms_);
  end_ms_            = in.t_ms;
  if (gap > kSlackMs) return false;
  if (gap < -kSlackMs) {
    last_gal_ = 0;  // Droplet's messages were held up: this one covers the interval before too
  } else {
    gal_ += last_gal_;
  }
  // The part between the stop and the start.
  int32_t a = static_cast<int32_t>(t0 - from_ms_), b = static_cast<int32_t>(in.t_ms - from_ms_);
  if (state_ == State::Closing) b = std::min(b, static_cast<int32_t>(to_ms_ - from_ms_));
  a         = std::max<int32_t>(a, 0);
  last_gal_ = b > a ? iv.flow_gpm * static_cast<float>(b - a) / 60000.0f : 0;
  return true;
}

void Drawdown::tick(const Inputs& in) {
  const bool news = in.droplet.interval.seq != seq_;
  if (news && (state_ == State::Idle || state_ == State::Waiting)) {
    seq_    = in.droplet.interval.seq;
    end_ms_ = in.t_ms;
  }
  if (state_ == State::Idle) return;
  const int8_t was = was_on_;
  was_on_          = in.pump_on;
  const char* bad  = in.pump_on < 0              ? "the pump's state is unknown"
                     : in.droplet.fresh != 1     ? "Droplet has no fresh reading"
                     : std::isnan(in.droplet.flow_gpm) ? "Droplet's flow is unknown"
                     : in.spoiled                ? "hydrant toggle or unmetered draw"
                                                 : nullptr;
  if (state_ == State::Waiting) {
    if (was != 1 || in.pump_on != 0) return;
    if (bad != nullptr) {
      note_ = bad;
      return;
    }
    state_   = State::Measuring;
    note_    = "";
    from_ms_ = in.t_ms;
    p1_stop_ = in.p1_psi;
    gal_ = last_gal_ = 0;
    LOG_I(kTag, "drawdown: measuring from p1=%.1f psi", d(p1_stop_));
    return;
  }
  if (bad != nullptr) {
    spoil(bad);
    return;
  }
  if (state_ == State::Measuring && in.pump_on == 1) {
    state_    = State::Closing;
    to_ms_    = in.t_ms;
    p1_start_ = in.p1_psi;
  }
  if (!interval(in)) {
    spoil("a Droplet volume was missed");
    return;
  }
  if (state_ != State::Closing || !news) return;
  result_ = Result{true, gal_ + last_gal_, (to_ms_ - from_ms_ + 500) / 1000, p1_stop_, p1_start_};
  state_  = State::Idle;
  LOG_I(kTag, "drawdown gal=%.2f dur_s=%u p1=%.1f to %.1f psi", d(result_.gal),
        static_cast<unsigned>(result_.dur_s), d(p1_stop_), d(p1_start_));
}

// --- reports ----------------------------------------------------------------------------

bool show_pump(const pump::View& v, const diagnostics::Sample* s, size_t n, size_t i, char* out,
               size_t cap) {
  constexpr size_t      kPerLine = 10;
  const pump::Baseline& b        = v.baseline;
  if (i == 0) {
    if (b.cycles_learned < 0) {
      std::snprintf(out, cap, "no baseline: pump_on_a and pump_off_a unset, or flash unread");
    } else if (b.cycles_learned < pump::kLearnN) {
      std::snprintf(out, cap, "learning: %d of %u healthy cycles", static_cast<int>(b.cycles_learned),
                    static_cast<unsigned>(pump::kLearnN));
    } else {
      std::snprintf(out, cap, "steady=%.2f A dev=%.3f peak=%.2f A surge_ms=%d", d(b.steady_a),
                    d(b.steady_dev_a), d(b.surge_peak_a), static_cast<int>(b.surge_ms));
    }
    return true;
  }
  if (i == 1) {
    std::snprintf(out, cap, "last start: %s", n > 0 ? "ms:A" : "no profile held, wait for the next");
    return true;
  }
  const size_t from = (i - 2) * kPerLine;
  if (from >= n) return false;
  size_t w = 0;
  out[0]   = '\0';
  for (size_t k = from; k < std::min(n, from + kPerLine) && w < cap; ++k) {
    w += static_cast<size_t>(std::snprintf(out + w, cap - w, "%s%u:%.2f", k > from ? " " : "",
                                           static_cast<unsigned>(s[k].t_ms), s[k].centi_a / 100.0));
  }
  return true;
}

bool show_drawdown(const Drawdown& m, size_t i, char* out, size_t cap) {
  const Drawdown::Result& r = m.result();
  if (i == 0) {
    if (!r.have) {
      std::snprintf(out, cap, "none measured since boot");
    } else {
      std::snprintf(out, cap, "gal=%.2f dur_s=%u p1=%.1f to %.1f psi", d(r.gal),
                    static_cast<unsigned>(r.dur_s), d(r.p1_stop_psi), d(r.p1_start_psi));
    }
    return true;
  }
  if (i > 1) return false;
  switch (m.state()) {
    case Drawdown::State::Idle:
      if (m.note()[0] == '\0') return false;
      std::snprintf(out, cap, "stopped: %s", m.note());
      return true;
    case Drawdown::State::Waiting:
      std::snprintf(out, cap, "waiting for the pump to run and stop%s%s",
                    m.note()[0] ? ". Last try: " : "", m.note());
      return true;
    case Drawdown::State::Measuring:
    case Drawdown::State::Closing:
      std::snprintf(out, cap, "measuring: %.2f gal so far", d(m.soFar()));
      return true;
  }
  return false;
}

bool show_decay(const leaks::View& v, size_t i, char* out, size_t cap) {
  const leaks::AwayTest& a = v.away;
  if (i == 0) {
    if (std::isnan(a.baseline_psi_min)) {
      std::snprintf(out, cap, "no baseline: needs an away test of %u min",
                    static_cast<unsigned>(leaks::kTestMinS / 60));
    } else {
      std::snprintf(out, cap, "baseline=%.4f psi/min", d(a.baseline_psi_min));
    }
    return true;
  }
  return leaks::show(v, i + 1, out, cap);  // its away test line
}

}  // namespace aqualink::commission

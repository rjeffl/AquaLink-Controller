// SPDX-License-Identifier: MIT
//
// FW-14: synthetic AI4 traces at 25 Hz through sensors/pump and logic/diagnostics (FR-WP1 to
// FR-WP11), ticked at 2 Hz as the logic task does. All currents are made up.

#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/features.h"
#include "sensors/pump.h"

using namespace aqualink;
using alerts::AlertId;
using config::Feature;
using config::FeatureMode;
using config::Key;

void setUp() {}
void tearDown() {}

namespace {

class FakeNvs : public storage::Backend {
 public:
  std::vector<uint8_t> rec;
  bool fail_write = false, fail_read = false;
  int  writes = 0;
  bool read(const char*, uint8_t* buf, size_t cap, size_t* len) override {
    *len = fail_read ? kReadError : rec.size();
    if (fail_read || rec.empty() || rec.size() > cap) return false;
    std::memcpy(buf, rec.data(), rec.size());
    return true;
  }
  bool write(const char*, const uint8_t* d, size_t n) override {
    if (fail_write) return false;
    rec.assign(d, d + n);
    ++writes;
    return true;
  }
  bool erase(const char*) override { return true; }
};

constexpr int64_t kNoon = 1800032400;  // 2027-01-15T17:00:00Z, noon Eastern

struct Bench {
  FakeNvs               own;
  FakeNvs&              nvs;
  config::Config        cfg;
  alerts::AlertRegistry reg;
  analog::FrontEnd      fe{cfg, reg};
  pump::Monitor         m{cfg, nvs, reg, fe};
  uint32_t ms;            // raw tick, may wrap
  uint64_t up = 0;        // ms since boot
  int64_t  unix0 = kNoon; // 0: unknown
  float    p1 = NAN;
  int8_t   di4 = -1;
  uint16_t rail = 5000;
  bool     bus = true;

  explicit Bench(FakeNvs* shared = nullptr, uint32_t start_ms = 1000, bool set = true)
      : nvs(shared ? *shared : own), ms(start_ms) {
    if (set) {
      const config::Change c[] = {{Key::PumpOnA, 3.0}, {Key::PumpOffA, 2.0}};
      TEST_ASSERT_TRUE(cfg.apply(c, 2) == config::SetError::Ok);
    }
    cfg.setFeature(Feature::Pump, FeatureMode::On);
    cfg.setFeature(Feature::Pressure, FeatureMode::On);
    features::apply(cfg, reg, now());
    m.begin(now());
  }
  clock::Now now() const {
    const uint32_t s = static_cast<uint32_t>(up / 1000);
    return clock::Now{s, unix0 ? unix0 + s : 0, ms};
  }
  void frame(float amps) {
    ms += 40;
    up += 40;
    if (bus) {
      analog::Frame f{};
      f.t_ms = ms;
      f.fresh = 0xFF;
      f.mv[2] = rail;
      f.mv[3] = static_cast<uint16_t>(std::lround(amps * 473.0f));
      fe.sample(f);
      m.sample(f);
    }
    if (up % 480 < 40) tick();
  }
  void tick() {
    fe.tick(ms, now());
    m.tick(pump::Inputs{ms, di4, p1, true}, now());
  }
  void hold(float amps, double s) {
    for (int i = 0, n = static_cast<int>(std::lround(s * 25)); i < n; ++i) {
      frame(amps + (amps > 1 ? 0.05f * (i % 3 - 1) : 0));
    }
  }
  // A start: `surge_s` at the peak, then steady for the rest of `run_s`; then `off_s` idle.
  void cycle(double run_s, double off_s, float steady = 8, float peak = 18, double surge_s = 0.4) {
    hold(peak, surge_s);
    hold(steady, run_s - surge_s);
    hold(0, off_s);
  }
  void learn() {
    hold(0, 2);
    for (int i = 0; i < pump::kLearnN; ++i) cycle(60, 600);
    TEST_ASSERT_EQUAL(pump::kLearnN, v().baseline.cycles_learned);
    TEST_ASSERT_EQUAL(0, reg.listedCount());
  }
  pump::View v() const { return m.view(); }
  const alerts::AlertRecord* rec(AlertId id) {
    static alerts::AlertRecord r[alerts::kAlertCount];
    const size_t n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) if (r[i].id == id) return &r[i];
    return nullptr;
  }
  bool active(AlertId id) { const auto* r = rec(id); return r && r->active; }
};

}  // namespace

// ---------------------------------------------------------------- readings and on/off

void test_scaling_and_first_reading() {
  Bench b;
  b.tick();
  TEST_ASSERT_TRUE(b.v().source == pump::Source::Di4);
  TEST_ASSERT_EQUAL(-1, b.v().ct_valid);
  TEST_ASSERT_EQUAL(-1, b.v().running);
  TEST_ASSERT_TRUE(std::isnan(b.v().current_a));
  b.hold(0, 0.5);
  TEST_ASSERT_TRUE(b.v().source == pump::Source::Ct);
  TEST_ASSERT_EQUAL(1, b.v().ct_valid);
  TEST_ASSERT_EQUAL(-1, b.v().running);  // the debounce hasn't passed
  b.hold(0, 1.5);
  TEST_ASSERT_EQUAL(0, b.v().running);
  b.hold(8, 2);
  TEST_ASSERT_EQUAL(1, b.v().running);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 8, b.v().current_a);
}

void test_unset_thresholds_read_unknown() {
  Bench b(nullptr, 1000, false);
  b.p1 = 40;
  b.hold(0, 5);
  b.p1 = 70;  // would be a CT fault
  b.hold(0, 60);
  b.hold(8, 30);
  const auto v = b.v();
  TEST_ASSERT_EQUAL(1, v.ct_valid);
  TEST_ASSERT_TRUE(v.source == pump::Source::Ct);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 8, v.current_a);
  TEST_ASSERT_EQUAL(-1, v.running);
  TEST_ASSERT_EQUAL(-1, v.starts_total);
  TEST_ASSERT_EQUAL(-1, v.cycles_today);
  TEST_ASSERT_TRUE(std::isnan(v.run_h_total));
  TEST_ASSERT_EQUAL(-1, v.baseline.cycles_learned);
  TEST_ASSERT_EQUAL(0, b.reg.listedCount());
}

void test_hysteresis_and_debounce() {
  Bench b;
  b.hold(0, 2);
  b.hold(8, 0.12);  // three samples: a blip
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(0, b.v().starts_total);
  b.hold(2.5f, 10);  // between the two: still off
  TEST_ASSERT_EQUAL(0, b.v().running);
  b.hold(8, 10);
  b.hold(2.5f, 10);  // still on
  TEST_ASSERT_EQUAL(1, b.v().running);
  b.hold(0, 0.6);  // a contactor bounce isn't a stop
  b.hold(8, 10);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(0, b.v().running);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);
  TEST_ASSERT_EQUAL(31, b.v().last_cycle.run_s);  // 30.6 s, the bounce included, the debounce not
  TEST_ASSERT_FLOAT_WITHIN(0.0005, 30.6 / 3600, b.v().run_h_total);
}

// ---------------------------------------------------------------- cycles

void test_cycle_record() {
  Bench b;
  b.p1 = 40;
  b.hold(0, 2);
  b.hold(18, 0.4);
  for (int i = 0; i < 60; ++i) {
    b.p1 = 40 + i / 3.0f;
    b.hold(8, 1);
  }
  b.p1 = 60;
  // The CT's lag as it stops doesn't reach the steady figures.
  for (float a : {7.0f, 5.0f, 3.5f, 2.6f}) b.frame(a);
  b.hold(0, 3);
  const auto c = b.v().last_cycle;
  TEST_ASSERT_TRUE(c.have);
  TEST_ASSERT_EQUAL(61, c.run_s);
  TEST_ASSERT_INT64_WITHIN(1, kNoon + 2, c.start_unix_s);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 8, c.steady_a);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.041f, c.steady_dev_a);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 8.05f, c.steady_max_a);
  TEST_ASSERT_EQUAL_FLOAT(40, c.p1_start_psi);
  TEST_ASSERT_EQUAL_FLOAT(60, c.p1_end_psi);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 20 / 60.6f, c.rise_psi_s);
}

void test_rolling_figures() {
  Bench b;
  b.hold(0, 2);
  for (int i = 0; i < 4; ++i) b.cycle(60, 540);
  TEST_ASSERT_TRUE(std::isnan(b.v().cycles_per_h));  // 40 minutes seen
  TEST_ASSERT_TRUE(std::isnan(b.v().duty_pct));
  TEST_ASSERT_EQUAL(60, b.v().mean_cycle_s);
  for (int i = 0; i < 8; ++i) b.cycle(60, 540);
  TEST_ASSERT_FLOAT_WITHIN(1, 6, b.v().cycles_per_h);  // the sixth is an hour old
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 10, b.v().duty_pct);
  TEST_ASSERT_EQUAL(12, b.v().starts_total);
  TEST_ASSERT_EQUAL(12, b.v().cycles_today);
  TEST_ASSERT_FLOAT_WITHIN(0.001, 0.2, b.v().run_h_total);
  b.hold(0, 3700);
  TEST_ASSERT_EQUAL_FLOAT(0, b.v().cycles_per_h);
}

void test_running_at_boot() {
  Bench b;
  b.hold(8, 30);
  TEST_ASSERT_EQUAL(1, b.v().running);
  TEST_ASSERT_EQUAL(0, b.v().starts_total);
  b.hold(0, 5);
  TEST_ASSERT_FALSE(b.v().last_cycle.have);
  TEST_ASSERT_FALSE(b.v().last_start.have);
  TEST_ASSERT_FLOAT_WITHIN(0.0005, 30.0 / 3600, b.v().run_h_total);
  b.cycle(20, 5);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);
  TEST_ASSERT_EQUAL(20, b.v().last_cycle.run_s);
}

// ---------------------------------------------------------------- the start

void test_start_metrics_and_clipping() {
  Bench b;
  b.hold(0, 2);
  b.cycle(60, 3, 8, 18, 0.4);
  auto s = b.v().last_start;
  TEST_ASSERT_TRUE(s.have);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 18, s.surge_peak_a);
  TEST_ASSERT_FALSE(s.surge_peak_clipped);
  TEST_ASSERT_EQUAL(400, s.surge_ms);
  TEST_ASSERT_EQUAL(1, s.surges);
  b.cycle(60, 3, 8, 21, 0.6);
  s = b.v().last_start;
  TEST_ASSERT_TRUE(s.surge_peak_clipped);
  TEST_ASSERT_EQUAL(600, s.surge_ms);
  // Stopped inside the window: the peak is real, the surge can't be judged.
  b.hold(18, 1.0);
  b.hold(0, 5);
  s = b.v().last_start;
  TEST_ASSERT_TRUE(s.have);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 18, s.surge_peak_a);
  TEST_ASSERT_EQUAL(-1, s.surge_ms);
  TEST_ASSERT_EQUAL(-1, s.surges);
  TEST_ASSERT_EQUAL(0, b.reg.listedCount());
}

void test_repeated_surge() {
  Bench b;
  b.hold(0, 2);
  b.hold(18, 0.32);
  b.hold(8, 0.32);
  b.hold(18, 0.32);
  b.hold(8, 20);
  TEST_ASSERT_EQUAL(2, b.v().last_start.surges);
  TEST_ASSERT_EQUAL(320, b.v().last_start.surge_ms);  // the first of them
  TEST_ASSERT_TRUE(b.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_TRUE(b.rec(AlertId::PumpStartDegraded)->log_only);
  TEST_ASSERT_EQUAL(0, b.reg.notifySeq());
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
  b.cycle(20, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_EQUAL(1, b.v().baseline.cycles_learned);
}

void test_slow_start_against_the_baseline() {
  Bench b;
  b.learn();
  TEST_ASSERT_EQUAL(400, b.v().baseline.surge_ms);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 8, b.v().baseline.steady_a);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 18, b.v().baseline.surge_peak_a);
  b.cycle(60, 600, 8, 18, 0.8);  // twice: not past it
  TEST_ASSERT_FALSE(b.active(AlertId::PumpStartDegraded));
  b.cycle(60, 600, 8, 18, 0.88);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_EQUAL(400, b.v().baseline.surge_ms);  // learned once
}

void test_start_that_never_settles() {
  Bench b;
  b.learn();
  b.hold(18, 5);
  TEST_ASSERT_EQUAL(2000, b.v().last_start.surge_ms);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_TRUE(b.active(AlertId::PumpOverload));
  TEST_ASSERT_NOT_NULL(std::strstr(b.rec(AlertId::PumpStartDegraded)->reason, "never settled"));
  b.hold(0, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpOverload));
  // The same while learning teaches nothing, clipped or not quite over in the window.
  Bench c;
  c.hold(0, 2);
  c.cycle(20, 30, 21, 21);
  c.cycle(20, 30, 8, 18, 2.6);
  TEST_ASSERT_EQUAL(0, c.v().baseline.cycles_learned);
}

void test_rising_trend() {
  diagnostics::Trend t;
  for (uint32_t ms : {400, 400, 400, 440, 440, 480, 480, 480, 480}) t.add(ms);
  TEST_ASSERT_FALSE(t.rising(10));  // nine
  t.add(520);
  TEST_ASSERT_TRUE(t.rising(10));
  t.add(480);
  TEST_ASSERT_FALSE(t.rising(10));
  t.clear();
  for (int i = 0; i < 20; ++i) t.add(400 + 400 * (i >= 15));
  TEST_ASSERT_FALSE(t.rising(10));  // one step isn't a trend

  Bench b;
  b.learn();
  for (int i = 0; i < 9; ++i) b.cycle(60, 600, 8, 18, 0.4 + 0.04 * i);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpStartDegraded));  // 720 ms: under twice, but rising
  TEST_ASSERT_NOT_NULL(std::strstr(b.rec(AlertId::PumpStartDegraded)->reason, "getting longer"));
}

// `pump_trend_n` (FR-WP4): each window looks only at its own starts.
void test_trend_at_5_10_and_20_starts() {
  for (size_t n : {5u, 10u, 20u}) {
    diagnostics::Trend t;
    t.add(900);  // before the window, and it would break the trend
    for (size_t i = 0; i < n; ++i) {
      TEST_ASSERT_FALSE(t.rising(n));
      t.add(400 + 40 * static_cast<uint32_t>(i));
    }
    TEST_ASSERT_TRUE(t.rising(n));
    TEST_ASSERT_FALSE(n < 20 && t.rising(n + 1));
    t.add(400);
    TEST_ASSERT_FALSE(t.rising(n));
  }
  // Through the monitor: when does a surge that grows by a sample at each start alert?
  for (int n : {5, 10, 20}) {
    Bench b;
    TEST_ASSERT_TRUE(b.cfg.set(Key::PumpTrendN, n) == config::SetError::Ok);
    TEST_ASSERT_TRUE(b.cfg.set(Key::PumpStartMargin, 5) == config::SetError::Ok);
    b.hold(0, 2);
    for (int i = 0; i < 21; ++i) b.cycle(60, 600, 8, 18, 1.4 - 0.04 * i);  // falling: no trend
    int starts = 1;  // the last of those is the first of the trend
    while (!b.active(AlertId::PumpStartDegraded) && starts < 25) {
      b.cycle(60, 600, 8, 18, 0.6 + 0.04 * starts);
      ++starts;
    }
    TEST_ASSERT_EQUAL(n, starts);
  }
}

// ---------------------------------------------------------------- runs

void test_overload() {
  Bench b;
  b.learn();
  b.hold(18, 0.4);
  b.hold(8, 10);
  b.hold(12, 1);  // over 1.4 x 8, but briefly
  b.hold(8, 10);
  TEST_ASSERT_NULL(b.rec(AlertId::PumpOverload));
  b.hold(12, 5);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpOverload));
  b.hold(8, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpOverload));
}

void test_dry_run_low_current() {
  Bench b;
  b.learn();
  b.cycle(3, 5, 4.5f);  // shorter than the hold
  TEST_ASSERT_NULL(b.rec(AlertId::PumpDryRun));
  b.hold(18, 0.4);
  b.hold(4.5f, 20);  // 56 %
  TEST_ASSERT_TRUE(b.active(AlertId::PumpDryRun));
  // A gap leaves it as it was, and so does finding the pump still dry.
  b.bus = false;
  b.hold(0, 10);
  b.bus = true;
  TEST_ASSERT_TRUE(b.active(AlertId::PumpDryRun));
  b.hold(4.5f, 20);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpDryRun));
  b.hold(0, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpDryRun));
}

void test_dry_run_long_run() {
  Bench b;  // needs no baseline
  b.hold(0, 2);
  b.hold(8, 895);
  TEST_ASSERT_NULL(b.rec(AlertId::PumpDryRun));
  b.hold(8, 10);
  TEST_ASSERT_TRUE(b.active(AlertId::PumpDryRun));
  b.hold(0, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpDryRun));
  TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
  Bench c;  // stops half a second short: the off debounce isn't running time
  c.hold(0, 2);
  c.hold(8, 899.48);
  c.hold(0, 5);
  TEST_ASSERT_EQUAL(899, c.v().last_cycle.run_s);
  TEST_ASSERT_NULL(c.rec(AlertId::PumpDryRun));
}

void test_short_cycle() {
  Bench b;
  b.hold(0, 2);
  for (int i = 0; i < 10; ++i) b.cycle(40, 200);
  TEST_ASSERT_NULL(b.rec(AlertId::PumpShortCycle));
  b.cycle(40, 200);  // the eleventh in the hour
  TEST_ASSERT_TRUE(b.active(AlertId::PumpShortCycle));
  b.hold(0, 1800);
  TEST_ASSERT_FALSE(b.active(AlertId::PumpShortCycle));

  Bench c;
  c.hold(0, 2);
  c.cycle(20, 300);
  c.cycle(20, 300);
  TEST_ASSERT_NULL(c.rec(AlertId::PumpShortCycle));
  c.cycle(20, 300);
  TEST_ASSERT_TRUE(c.active(AlertId::PumpShortCycle));
}

// ---------------------------------------------------------------- the CT

void test_dead_ct_during_a_pressure_rise() {
  Bench b;
  b.p1 = 40;
  b.hold(0, 60);
  for (int i = 0; i < 20; ++i) {  // the pump fills the tank, and AI4 shows nothing
    b.p1 += 1;
    b.hold(0, 4);
  }
  TEST_ASSERT_TRUE(b.active(AlertId::CtFault));
  TEST_ASSERT_EQUAL(0, b.v().ct_valid);
  TEST_ASSERT_EQUAL(-1, b.v().running);
  TEST_ASSERT_TRUE(std::isnan(b.v().current_a));
  TEST_ASSERT_TRUE(b.v().source == pump::Source::Ct);  // never back to DI 4 by itself
  b.hold(0, 7200);
  TEST_ASSERT_TRUE(b.active(AlertId::CtFault));
  // `pressure` off and on again: the registry drops it, and it's raised again.
  b.cfg.setFeature(Feature::Pressure, FeatureMode::Off);
  features::apply(b.cfg, b.reg, b.now());
  TEST_ASSERT_NULL(b.rec(AlertId::CtFault));
  b.m.tick(pump::Inputs{b.ms, -1, NAN, false}, b.now());
  b.cfg.setFeature(Feature::Pressure, FeatureMode::On);
  features::apply(b.cfg, b.reg, b.now());
  b.hold(0, 1);
  TEST_ASSERT_TRUE(b.active(AlertId::CtFault));
  // Current proves it works. The start wasn't watched, so it isn't one.
  b.hold(8, 5);
  TEST_ASSERT_FALSE(b.active(AlertId::CtFault));
  TEST_ASSERT_EQUAL(1, b.v().ct_valid);
  TEST_ASSERT_EQUAL(1, b.v().running);
  TEST_ASSERT_EQUAL(0, b.v().starts_total);
}

void test_ct_dies_while_the_pump_runs() {
  Bench b;
  b.p1 = 40;
  b.hold(0, 2);
  b.hold(8, 10);
  for (int i = 0; i < 20; ++i) {
    b.p1 += 1;
    b.hold(0, 4);
  }
  TEST_ASSERT_EQUAL(0, b.v().ct_valid);
}

void test_rises_that_are_not_a_ct_fault() {
  Bench b;
  b.p1 = 40;
  b.hold(0, 60);
  for (int i = 0; i < 20; ++i) {  // the pump, with current
    b.p1 += 1;
    b.hold(8, 4);
  }
  b.hold(0, 30);
  b.p1 = 40;  // a draw, then slowly up: 14 psi in any 5 minutes
  b.hold(0, 400);
  for (int i = 0; i < 40; ++i) {
    b.p1 += 0.5f;
    b.hold(0, 11);
  }
  b.hold(0, 400);
  b.p1 = 95;  // a spike
  b.hold(0, 1);
  b.p1 = 60;
  b.hold(0, 60);
  TEST_ASSERT_NULL(b.rec(AlertId::CtFault));
  TEST_ASSERT_EQUAL(1, b.v().ct_valid);
}

// ---------------------------------------------------------------- gaps and wrap

void test_gap_or_fault_in_mid_cycle() {
  for (int how = 0; how < 2; ++how) {
    Bench b;
    b.hold(0, 2);
    b.hold(18, 0.4);
    b.hold(8, 20);
    if (how == 0) b.bus = false;
    if (how == 1) b.rail = 3000;
    b.hold(8, 10);
    TEST_ASSERT_EQUAL(-1, b.v().running);
    TEST_ASSERT_EQUAL(-1, b.v().ct_valid);
    TEST_ASSERT_TRUE(std::isnan(b.v().current_a));
    TEST_ASSERT_TRUE(b.v().source == pump::Source::Ct);
    b.bus  = true;
    b.rail = 5000;
    b.hold(8, 20);
    TEST_ASSERT_EQUAL(1, b.v().running);
    b.hold(0, 5);
    TEST_ASSERT_EQUAL(1, b.v().starts_total);
    TEST_ASSERT_FALSE(b.v().last_cycle.have);
    TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
    TEST_ASSERT_FLOAT_WITHIN(0.0005, 39.4 / 3600, b.v().run_h_total);  // less the gap and recovery
  }
}

void test_short_gap_in_the_start_window() {
  Bench b;
  b.hold(0, 2);
  b.hold(18, 0.4);
  b.bus = false;
  b.hold(8, 0.6);
  b.bus = true;
  b.hold(8, 20);
  TEST_ASSERT_TRUE(b.v().last_start.have);
  TEST_ASSERT_TRUE(std::isnan(b.v().last_start.surge_peak_a));
  TEST_ASSERT_EQUAL(-1, b.v().last_start.surge_ms);
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(21, b.v().last_cycle.run_s);  // the cycle itself is whole
  TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
}

void test_millis_wrap() {
  Bench b(nullptr, UINT32_MAX - 12000);
  b.hold(0, 2);
  b.cycle(20, 5);  // the wrap falls in the run
  TEST_ASSERT_LESS_THAN(100000u, b.ms);
  TEST_ASSERT_EQUAL(20, b.v().last_cycle.run_s);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);
  TEST_ASSERT_EQUAL(400, b.v().last_start.surge_ms);
  TEST_ASSERT_INT64_WITHIN(1, kNoon + 2, b.v().last_cycle.start_unix_s);
}

// ---------------------------------------------------------------- the gain

void test_gain_change_in_mid_cycle() {
  FakeNvs nvs;
  Bench   b(&nvs);
  b.learn();
  const auto was = b.v().baseline;
  b.hold(18, 0.4);
  b.hold(8, 20);
  const float g = 0.473f * 0.8f;  // the same volts are now 10 A
  TEST_ASSERT_TRUE(b.cfg.setCtGain(g));
  b.hold(8, 20);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 10, b.v().current_a);
  TEST_ASSERT_EQUAL(1, b.v().running);
  TEST_ASSERT_FALSE(b.v().last_start.have);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, was.steady_a / 0.8f, b.v().baseline.steady_a);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, was.surge_peak_a / 0.8f, b.v().baseline.surge_peak_a);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, was.steady_dev_a / 0.8f, b.v().baseline.steady_dev_a);
  TEST_ASSERT_EQUAL(was.surge_ms, b.v().baseline.surge_ms);
  b.hold(0, 600);
  TEST_ASSERT_FALSE(b.v().last_cycle.have);  // dropped: half of it was on the other scale
  TEST_ASSERT_EQUAL(11, b.v().starts_total);
  b.cycle(60, 600);
  TEST_ASSERT_TRUE(b.v().last_cycle.have);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 10, b.v().last_cycle.steady_a);
  TEST_ASSERT_EQUAL(400, b.v().last_start.surge_ms);
  TEST_ASSERT_EQUAL(0, b.reg.listedCount());
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  // The record knows its scale: a restart with another gain in force, or the same one.
  for (float now : {g, 0.473f}) {
    Bench n(&nvs);
    n.cfg.setCtGain(now);
    n.m.begin(n.now());
    n.hold(0, 2);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, was.steady_a * 0.473f / now, n.v().baseline.steady_a);
  }
}

// Above 0.495 V per amp the Waveshare's 10 V ends before the CT's 20 A.
void test_clip_at_the_module_limit() {
  Bench b;
  b.cfg.setCtGain(0.6f);
  b.hold(0, 2);
  b.cycle(20, 3, 8, 21, 0.4);  // 9.93 V, or 16.6 A
  TEST_ASSERT_TRUE(b.v().last_start.surge_peak_clipped);
}

// ---------------------------------------------------------------- midnight

void test_local_day() {
  uint32_t s = 0;
  const int32_t d = pump::local_day(clock::unix_from_utc(2027, 1, 15, 5, 0, 0), &s);  // 00:00 EST
  TEST_ASSERT_EQUAL(0, s);
  TEST_ASSERT_EQUAL(d - 1, pump::local_day(clock::unix_from_utc(2027, 1, 15, 4, 59, 59), &s));
  TEST_ASSERT_EQUAL(86399, s);
  pump::local_day(clock::unix_from_utc(2027, 7, 4, 4, 0, 0), &s);  // 00:00 EDT
  TEST_ASSERT_EQUAL(0, s);
  // The changes: 2027-03-14 02:00 EST and 2027-11-07 02:00 EDT.
  pump::local_day(clock::unix_from_utc(2027, 3, 14, 6, 59, 59), &s);
  TEST_ASSERT_EQUAL(2 * 3600 - 1, s);
  pump::local_day(clock::unix_from_utc(2027, 3, 14, 7, 0, 0), &s);
  TEST_ASSERT_EQUAL(3 * 3600, s);
  pump::local_day(clock::unix_from_utc(2027, 11, 7, 5, 59, 59), &s);
  TEST_ASSERT_EQUAL(2 * 3600 - 1, s);
  pump::local_day(clock::unix_from_utc(2027, 11, 7, 6, 0, 0), &s);
  TEST_ASSERT_EQUAL(1 * 3600, s);
  // New Year, over the years' drift against the mean year.
  for (int y = 2025; y < 2060; ++y) {
    const int32_t a = pump::local_day(clock::unix_from_utc(y, 1, 1, 4, 59, 59), &s);
    TEST_ASSERT_EQUAL(86399, s);
    TEST_ASSERT_EQUAL(a + 1, pump::local_day(clock::unix_from_utc(y, 1, 1, 5, 0, 0), &s));
    TEST_ASSERT_EQUAL(0, s);
  }
}

// Every minute of the two days around each change, and of a plain one: one turn, at 00:00.
void test_each_day_turns_once() {
  const struct { int m, d, hours; } kDays[] = {{3, 14, 23}, {11, 7, 25}, {6, 1, 24}};
  for (const auto& k : kDays) {
    const int64_t from = clock::unix_from_utc(2027, k.m, k.d, 0, 0, 0);
    uint32_t      s = 0;
    int32_t       day = pump::local_day(from, &s);
    int64_t       turns[2] = {0, 0};
    int           n = 0;
    for (int64_t t = from; t < from + 40 * 3600; t += 60) {
      const int32_t now = pump::local_day(t, &s);
      if (now == day) continue;
      TEST_ASSERT_EQUAL(day + 1, now);
      TEST_ASSERT_EQUAL(0, s);
      TEST_ASSERT_LESS_THAN(2, n);
      turns[n++] = t;
      day        = now;
    }
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL(k.hours * 3600, turns[1] - turns[0]);
  }
}

// NTP sets the clock back over midnight: the count isn't cleared a second time.
void test_clock_set_back_over_midnight() {
  Bench b;
  b.unix0 = clock::unix_from_utc(2027, 1, 16, 4, 58, 0);  // 23:58
  b.hold(0, 2);
  b.cycle(40, 100);  // 00:00:22
  TEST_ASSERT_EQUAL(0, b.v().cycles_today);
  b.cycle(40, 10);
  TEST_ASSERT_EQUAL(1, b.v().cycles_today);
  b.unix0 -= 100;  // 23:59:32
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(1, b.v().cycles_today);
  b.hold(0, 60);  // midnight again
  TEST_ASSERT_EQUAL(1, b.v().cycles_today);
  b.hold(0, 86400);
  TEST_ASSERT_EQUAL(0, b.v().cycles_today);
  // A clock that was days ahead is put right.
  b.cycle(40, 10);
  b.unix0 -= 5 * 86400;
  b.hold(0, 1);
  TEST_ASSERT_EQUAL(0, b.v().cycles_today);
}

void test_midnight_with_a_known_clock() {
  Bench b;
  b.unix0 = clock::unix_from_utc(2027, 1, 16, 4, 50, 0);  // 23:50
  b.hold(0, 2);
  b.cycle(60, 60);
  b.cycle(60, 60);
  TEST_ASSERT_EQUAL(2, b.v().cycles_today);
  b.hold(0, 400);
  TEST_ASSERT_EQUAL(0, b.v().cycles_today);
  b.cycle(60, 60);
  TEST_ASSERT_EQUAL(1, b.v().cycles_today);
  TEST_ASSERT_EQUAL(3, b.v().starts_total);
}

void test_midnight_with_an_unknown_clock() {
  Bench b;
  b.unix0 = 0;
  b.hold(0, 2);
  b.cycle(60, 60);
  TEST_ASSERT_EQUAL(-1, b.v().cycles_today);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);
  TEST_ASSERT_EQUAL(0, b.v().last_cycle.start_unix_s);
  b.unix0 = kNoon;
  b.hold(0, 1);
  TEST_ASSERT_EQUAL(1, b.v().cycles_today);  // it was today
  Bench c;
  c.unix0 = 0;
  c.hold(0, 2);
  c.cycle(60, 60);
  c.unix0 = clock::unix_from_utc(2027, 1, 16, 5, 0, 0) - static_cast<int64_t>(c.up / 1000);  // 00:00
  c.hold(0, 1);
  TEST_ASSERT_EQUAL(0, c.v().cycles_today);  // it was yesterday
}

// ---------------------------------------------------------------- flash

void test_record_survives_a_restart() {
  FakeNvs nvs;
  Bench   b(&nvs);
  b.learn();  // 110 minutes
  TEST_ASSERT_LESS_OR_EQUAL(4, nvs.writes);
  b.cycle(60, 10);
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  const int w = nvs.writes;
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  TEST_ASSERT_EQUAL(w, nvs.writes);  // nothing pending
  Bench n(&nvs);
  n.m.begin(n.now());  // again: the record isn't added twice
  n.unix0 = b.now().unix_s;
  n.hold(0, 2);
  TEST_ASSERT_EQUAL(11, n.v().starts_total);
  TEST_ASSERT_EQUAL(11, n.v().cycles_today);
  TEST_ASSERT_FLOAT_WITHIN(0.0005, b.v().run_h_total, n.v().run_h_total);
  TEST_ASSERT_EQUAL(10, n.v().baseline.cycles_learned);
  TEST_ASSERT_EQUAL_FLOAT(b.v().baseline.steady_a, n.v().baseline.steady_a);
  TEST_ASSERT_EQUAL(400, n.v().baseline.surge_ms);
}

// A restart between a start and the next tick.
void test_flush_dates_the_latest_start() {
  FakeNvs nvs;
  Bench   b(&nvs);
  b.hold(0, 2);
  while (b.up % 480 != 0) b.frame(0);
  for (int i = 0; i < 8; ++i) b.frame(18);
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  Bench n(&nvs);
  n.hold(0, 2);
  TEST_ASSERT_EQUAL(1, n.v().starts_total);
  TEST_ASSERT_EQUAL(1, n.v().cycles_today);
}

void test_failed_write() {
  FakeNvs nvs;
  Bench   b(&nvs);
  nvs.fail_write = true;
  b.hold(0, 2);
  b.cycle(60, 60);
  TEST_ASSERT_FALSE(b.m.flush(b.now()));
  b.hold(0, 3700);
  TEST_ASSERT_EQUAL(1, b.v().starts_total);  // still counting
  nvs.fail_write = false;
  b.hold(0, 3700);  // tried again by itself
  TEST_ASSERT_EQUAL(1, nvs.writes);
  Bench n(&nvs);
  n.hold(0, 2);
  TEST_ASSERT_EQUAL(1, n.v().starts_total);
}

// A version 1 record, which held 10 starts, keeps its totals, baselines and trend.
void test_version_1_record_loads() {
  FakeNvs nvs;
  Bench   b(&nvs);
  b.learn();
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  TEST_ASSERT_EQUAL(2, nvs.rec[4]);
  TEST_ASSERT_EQUAL(10, nvs.rec[7]);
  auto seal = [](std::vector<uint8_t> r) {
    const uint32_t crc = storage::crc32(r.data(), r.size());
    for (int i = 0; i < 4; ++i) r.push_back(static_cast<uint8_t>(crc >> (8 * i)));
    return r;
  };
  std::vector<uint8_t> v1(nvs.rec.begin(), nvs.rec.begin() + 48 + 2 * 10);
  v1[4]         = 1;
  const auto ok = seal(v1);
  TEST_ASSERT_EQUAL(72, ok.size());
  nvs.rec = ok;
  Bench n(&nvs);
  n.hold(0, 2);
  TEST_ASSERT_EQUAL(10, n.v().starts_total);
  TEST_ASSERT_FLOAT_WITHIN(0.0005, b.v().run_h_total, n.v().run_h_total);
  TEST_ASSERT_EQUAL(10, n.v().baseline.cycles_learned);
  TEST_ASSERT_EQUAL_FLOAT(b.v().baseline.steady_a, n.v().baseline.steady_a);
  TEST_ASSERT_EQUAL(400, n.v().baseline.surge_ms);
  // Its ten starts count: four longer ones make a trend of 10.
  for (int i = 1; i < 4; ++i) n.cycle(60, 600, 8, 18, 0.4 + 0.04 * i);
  TEST_ASSERT_TRUE(n.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_TRUE(n.m.flush(n.now()));
  TEST_ASSERT_EQUAL(2, nvs.rec[4]);  // written as version 2 from here
  TEST_ASSERT_EQUAL(13, nvs.rec[7]);
  Bench m(&nvs);
  m.hold(0, 2);
  TEST_ASSERT_EQUAL(13, m.v().starts_total);
  // Not sound: a version 1 record that says it has more than 10, a version to come, a cut one.
  for (int bad = 0; bad < 3; ++bad) {
    auto r = v1;
    if (bad == 0) r[7] = 11;
    if (bad == 1) r[4] = 3;
    if (bad == 2) r.pop_back();
    nvs.rec = seal(r);
    Bench c(&nvs);
    c.hold(0, 2);
    TEST_ASSERT_EQUAL(0, c.v().starts_total);
  }
}

// FR-C4: the samples of the latest start, until something replaces them.
void test_start_profile() {
  Bench                      b;
  const diagnostics::Sample* s = nullptr;
  b.hold(0, 2);
  TEST_ASSERT_EQUAL(0, b.m.startProfile(&s));
  b.hold(18, 0.4);
  b.hold(8, 1);
  TEST_ASSERT_EQUAL(0, b.m.startProfile(&s));  // the window isn't over
  b.hold(8, 10);
  TEST_ASSERT_EQUAL(50, b.m.startProfile(&s));
  TEST_ASSERT_EQUAL(0, s[0].t_ms);
  TEST_ASSERT_INT_WITHIN(5, 1800, s[0].centi_a);
  TEST_ASSERT_EQUAL(1960, s[49].t_ms);
  TEST_ASSERT_INT_WITHIN(10, 800, s[49].centi_a);
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(50, b.m.startProfile(&s));
  b.hold(18, 0.4);
  TEST_ASSERT_EQUAL(0, b.m.startProfile(&s));  // the next start
  b.hold(8, 10);
  TEST_ASSERT_EQUAL(50, b.m.startProfile(&s));
  TEST_ASSERT_TRUE(b.cfg.setCtGain(0.5f));  // the samples are in the old amps
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(0, b.m.startProfile(&s));
}

void test_unreadable_record() {
  FakeNvs nvs;
  {
    Bench b(&nvs);
    b.learn();
    TEST_ASSERT_TRUE(b.m.flush(b.now()));
  }
  const auto saved = nvs.rec;
  // A read error: nothing is written over it, and its totals come back when it's read.
  nvs.fail_read = true;
  Bench b(&nvs);
  b.hold(0, 2);
  b.cycle(60, 60);
  TEST_ASSERT_EQUAL(-1, b.v().starts_total);
  TEST_ASSERT_EQUAL(-1, b.v().cycles_today);
  TEST_ASSERT_EQUAL(-1, b.v().baseline.cycles_learned);
  TEST_ASSERT_FALSE(b.m.flush(b.now()));
  TEST_ASSERT_TRUE(b.m.resetStart(b.now()) == false);
  TEST_ASSERT_TRUE(saved == nvs.rec);
  nvs.fail_read = false;
  b.hold(0, 61);
  TEST_ASSERT_EQUAL(11, b.v().starts_total);
  TEST_ASSERT_EQUAL_FLOAT(8, std::round(b.v().baseline.steady_a));
  TEST_ASSERT_EQUAL(-1, b.v().baseline.surge_ms);  // reset meanwhile, so not taken back
  // A corrupt one starts from 0, and is replaced.
  nvs.rec     = saved;
  nvs.rec[20] ^= 1;
  Bench c(&nvs);
  c.hold(0, 2);
  TEST_ASSERT_EQUAL(0, c.v().starts_total);
  c.cycle(60, 60);
  TEST_ASSERT_TRUE(c.m.flush(c.now()));
  Bench d(&nvs);
  d.hold(0, 2);
  TEST_ASSERT_EQUAL(1, d.v().starts_total);
}

void test_resets() {
  FakeNvs nvs;
  Bench   b(&nvs);
  b.learn();
  TEST_ASSERT_TRUE(b.m.resetStart(b.now()));
  b.hold(0, 1);
  TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
  TEST_ASSERT_EQUAL(-1, b.v().baseline.surge_ms);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 8, b.v().baseline.steady_a);  // the other stays
  TEST_ASSERT_TRUE(b.m.resetCurrent(b.now()));
  b.hold(0, 1);
  TEST_ASSERT_TRUE(std::isnan(b.v().baseline.steady_a));
  TEST_ASSERT_EQUAL(10, b.v().starts_total);
  for (int i = 0; i < pump::kLearnN; ++i) b.cycle(60, 600, 6);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 6, b.v().baseline.steady_a);
  // FR-C9, in the middle of a run.
  b.hold(6, 20);
  TEST_ASSERT_TRUE(b.m.forget(b.now()));
  b.hold(6, 20);
  b.hold(0, 5);
  TEST_ASSERT_EQUAL(0, b.v().starts_total);
  TEST_ASSERT_EQUAL(0, b.v().cycles_today);
  TEST_ASSERT_EQUAL(0, b.v().baseline.cycles_learned);
  TEST_ASSERT_FALSE(b.v().last_cycle.have);
  nvs.fail_write = true;
  TEST_ASSERT_FALSE(b.m.forget(b.now()));
}

void test_off_and_back() {
  Bench b;
  b.learn();
  b.hold(18, 5);  // overload, a bad start
  TEST_ASSERT_TRUE(b.active(AlertId::PumpOverload));
  b.m.flush(b.now());
  b.m.stop(b.now());
  TEST_ASSERT_FALSE(b.active(AlertId::PumpOverload));
  TEST_ASSERT_FALSE(b.active(AlertId::PumpStartDegraded));
  TEST_ASSERT_TRUE(b.v().source == pump::Source::Di4);
  TEST_ASSERT_EQUAL(-1, b.v().running);
  b.up += 7200000;  // two hours without a frame
  b.ms += 7200000;
  b.fe.stop(b.now());
  b.hold(8, 10);
  TEST_ASSERT_EQUAL(1, b.v().running);
  TEST_ASSERT_EQUAL(11, b.v().starts_total);  // found running
  TEST_ASSERT_EQUAL(10, b.v().baseline.cycles_learned);
  TEST_ASSERT_FALSE(b.v().last_cycle.have);
  TEST_ASSERT_TRUE(b.v().duty_pct != b.v().duty_pct);
}

void test_show() {
  Bench b;
  b.learn();
  char   line[160];
  size_t n = 0;
  while (pump::show(b.v(), n, line, sizeof line)) {
    TEST_ASSERT_LESS_THAN(120, std::strlen(line));
    ++n;
  }
  TEST_ASSERT_EQUAL(5, n);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_scaling_and_first_reading);
  RUN_TEST(test_unset_thresholds_read_unknown);
  RUN_TEST(test_hysteresis_and_debounce);
  RUN_TEST(test_cycle_record);
  RUN_TEST(test_rolling_figures);
  RUN_TEST(test_running_at_boot);
  RUN_TEST(test_start_metrics_and_clipping);
  RUN_TEST(test_repeated_surge);
  RUN_TEST(test_slow_start_against_the_baseline);
  RUN_TEST(test_start_that_never_settles);
  RUN_TEST(test_rising_trend);
  RUN_TEST(test_trend_at_5_10_and_20_starts);
  RUN_TEST(test_version_1_record_loads);
  RUN_TEST(test_start_profile);
  RUN_TEST(test_overload);
  RUN_TEST(test_dry_run_low_current);
  RUN_TEST(test_dry_run_long_run);
  RUN_TEST(test_short_cycle);
  RUN_TEST(test_dead_ct_during_a_pressure_rise);
  RUN_TEST(test_ct_dies_while_the_pump_runs);
  RUN_TEST(test_rises_that_are_not_a_ct_fault);
  RUN_TEST(test_gap_or_fault_in_mid_cycle);
  RUN_TEST(test_short_gap_in_the_start_window);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_local_day);
  RUN_TEST(test_each_day_turns_once);
  RUN_TEST(test_clock_set_back_over_midnight);
  RUN_TEST(test_gain_change_in_mid_cycle);
  RUN_TEST(test_clip_at_the_module_limit);
  RUN_TEST(test_midnight_with_a_known_clock);
  RUN_TEST(test_midnight_with_an_unknown_clock);
  RUN_TEST(test_record_survives_a_restart);
  RUN_TEST(test_flush_dates_the_latest_start);
  RUN_TEST(test_failed_write);
  RUN_TEST(test_unreadable_record);
  RUN_TEST(test_resets);
  RUN_TEST(test_off_and_back);
  RUN_TEST(test_show);
  return UNITY_END();
}

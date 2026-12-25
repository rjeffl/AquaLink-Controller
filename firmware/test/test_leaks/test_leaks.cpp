// SPDX-License-Identifier: MIT
//
// FW-16: unmetered draw, hydrant toggle, passive decay and the away decay test, on their own and
// through logic/controller.

#include <unity.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/features.h"
#include "logic/leaks.h"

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
  std::map<std::string, std::vector<uint8_t>> data;
  bool fail_write = false, fail_read = false;
  int  writes = 0;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    const auto it = data.find(key);
    *len          = fail_read ? kReadError : it == data.end() ? 0 : it->second.size();
    if (fail_read || *len == 0 || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t n) override {
    if (fail_write) return false;
    data[key].assign(d, d + n);
    ++writes;
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

constexpr int64_t kNoon = 1800032400;  // 2027-01-15T17:00:00Z, noon Eastern

struct Bench {
  config::Config        cfg;
  FakeNvs&              be;
  alerts::AlertRegistry reg;
  leaks::Monitor        m{cfg, be, reg};
  leaks::Inputs         in;
  uint32_t              ms   = 0;
  uint32_t              s    = 0;
  int64_t               wall = kNoon;  // at s == 0. 0: unknown
  // The plant.
  double   p1       = 50;
  double   fall     = 0;     // psi per minute
  float    flow     = 0;     // what a message says
  uint32_t every    = 30;    // between messages
  bool     droplet  = true;  // messages arrive
  uint32_t last_msg = 0;
  uint32_t chain    = 0;     // messages since the last silence

  explicit Bench(FakeNvs& nvs) : be(nvs) {
    for (Feature f : {Feature::Pressure, Feature::Pump, Feature::Droplet}) {
      cfg.setFeature(f, FeatureMode::On);
    }
    in.pump_on       = 0;
    in.valve_powered = true;
    m.begin(now());
  }
  clock::Now now() const { return clock::Now{s, wall ? wall + s : 0, ms}; }
  void       feature(Feature f, FeatureMode mode) {
    cfg.setFeature(f, mode);
    if (mode == FeatureMode::Off) m.featureOff(now());
    features::apply(cfg, reg, now());
  }
  void tick() {
    ++s;
    ms += 1000;
    p1 = std::fmax(0, p1 - fall / 60);
    in.t_ms = ms;
    droplet::View& d = in.droplet;
    if (droplet && s - last_msg >= every) {
      last_msg = s;
      if (++chain > 1) {
        ++d.interval.seq;
        d.flow_gpm = flow;
      }
      d.fresh = 1;  // with one message, the flow is still unknown
    } else if (s - last_msg > 45) {
      chain      = 0;
      d.fresh    = 0;
      d.flow_gpm = NAN;
    }
    pressure::Channel& c = in.pressure.p[0];
    c.psi = c.mean = static_cast<float>(p1);
    m.tick(in, now());
  }
  void run(uint32_t n) {
    while (n--) tick();
  }
  void pressureValid(bool v) { in.pressure.p[0].valid = v; }
  Bench& shutdown(double fall_psi_min) {
    in.away = in.system_off = true;
    in.valve_powered        = false;
    droplet                 = true;
    fall                    = fall_psi_min;
    return *this;
  }
  void start() {
    in.away = in.system_off = false;
    in.valve_powered        = true;
    fall                    = 0;
    p1                      = 50;
    run(5);
  }
  leaks::View v() const { return m.view(); }
  bool        active(AlertId id) {
    static alerts::AlertRecord r[alerts::kAlertCount];
    const size_t               n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return r[i].active;
    }
    return false;
  }
};

// Quiet for a while, with P1 reading, then the pump comes on.
void begin_draw(Bench& b) {
  b.pressureValid(true);
  b.run(100);
  TEST_ASSERT_EQUAL(0, b.v().unmetered_draw);
  b.in.pump_on = 1;
}

}  // namespace

void test_unknown_until_told() {
  FakeNvs be;
  Bench   b(be);
  b.droplet    = false;
  b.in.pump_on = -1;
  b.m.tick(leaks::Inputs{}, clock::Now{1, 0});
  const leaks::View v = b.v();
  TEST_ASSERT_EQUAL(-1, v.unmetered_draw);
  TEST_ASSERT_EQUAL(-1, v.unmetered_draw_s);
  TEST_ASSERT_EQUAL(0, v.hydrant);
  TEST_ASSERT_TRUE(std::isnan(v.decay_psi_min));
  TEST_ASSERT_FALSE(v.away.have);
}

void test_draw_needs_a_message_after_the_debounce() {
  FakeNvs be;
  Bench   b(be);
  begin_draw(b);
  uint32_t n = 0;
  while (b.v().unmetered_draw == 0 && n < 100) {
    b.tick();
    ++n;
  }
  TEST_ASSERT_EQUAL(1, b.v().unmetered_draw);
  TEST_ASSERT_EQUAL(b.s, b.last_msg);
  TEST_ASSERT_TRUE(n > 15 && n <= 46);
  b.run(60);
  TEST_ASSERT_EQUAL(60, b.v().unmetered_draw_s);
  TEST_ASSERT_EQUAL(0, b.reg.listedCount());
  b.in.pump_on = 0;
  b.tick();
  TEST_ASSERT_EQUAL(0, b.v().unmetered_draw);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw_s);
  // Metered use isn't one.
  b.in.pump_on = 1;
  b.flow       = 3;
  b.every      = 5;
  b.run(10);
  TEST_ASSERT_EQUAL(0, b.v().unmetered_draw);
  b.run(2000);
  TEST_ASSERT_EQUAL(0, b.v().unmetered_draw);
  TEST_ASSERT_EQUAL(0, b.reg.listedCount());
}

void test_long_draw_escalates_once() {
  FakeNvs be;
  Bench   b(be);
  begin_draw(b);
  b.run(1190);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.run(70);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  TEST_ASSERT_TRUE(b.reg.logOnly(AlertId::UnmeteredDraw));
  b.in.pump_on = 0;
  b.tick();
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
}

void test_unknown_is_never_no_flow_or_pump_off() {
  FakeNvs be;
  Bench   b(be);
  begin_draw(b);
  b.run(1300);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  // Droplet goes stale: unknown, and the alert stays as it was.
  b.droplet = false;
  b.run(100);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  b.in.pump_on = 0;
  b.run(5);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);  // FR-D1, even with the pump off
  // Fresh with the flow still unknown.
  b.droplet = true;
  b.tick();
  TEST_ASSERT_EQUAL(1, b.in.droplet.fresh);
  TEST_ASSERT_TRUE(std::isnan(b.in.droplet.flow_gpm));
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);
  b.run(40);
  TEST_ASSERT_EQUAL(0, b.v().unmetered_draw);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  // The pump unknown.
  b.in.pump_on = -1;
  b.run(3000);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);
  TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
}

void test_draw_goes_on_over_a_short_gap() {
  FakeNvs be;
  Bench   b(be);
  begin_draw(b);
  b.run(700);
  const int32_t before = b.v().unmetered_draw_s;
  b.in.pump_on         = -1;
  b.run(200);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);
  b.in.pump_on = 1;
  b.tick();
  TEST_ASSERT_EQUAL(1, b.v().unmetered_draw);
  TEST_ASSERT_EQUAL(before, b.v().unmetered_draw_s);  // the gap isn't counted
  b.run(1200 - static_cast<uint32_t>(before) - 1);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.run(1);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  // A longer one: a new draw.
  b.in.pump_on = -1;
  b.run(400);
  b.in.pump_on = 1;
  b.run(60);
  TEST_ASSERT_EQUAL(1, b.v().unmetered_draw);
  TEST_ASSERT_LESS_THAN(60, b.v().unmetered_draw_s);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
}

// FR-D3: 5 minutes at night, at once while away, 20 minutes at any hour.
void test_quiet_hours_and_away() {
  // {seconds from noon, wall clock known, away, seconds until the alert}
  const struct { int32_t at; bool wall, away; int32_t after; } cases[] = {
      {0, true, false, 1200},                // noon
      {13 * 3600, true, false, 300},         // 01:00
      {18 * 3600 - 900, true, false, 300},   // 05:45
      {18 * 3600, true, false, 1200},        // 06:00
      {0, true, true, 0},                    // noon, away
      {13 * 3600, true, true, 0},            // at night, away
      {0, false, false, 1200},               // the wall clock unknown
      {0, false, true, 0},
  };
  for (const auto& c : cases) {
    FakeNvs be;
    Bench   b(be);
    b.wall    = c.wall ? kNoon + c.at : 0;
    b.in.away = c.away;
    begin_draw(b);
    while (b.v().unmetered_draw != 1) b.tick();
    while (!b.active(AlertId::UnmeteredDraw) && b.v().unmetered_draw_s < 3000) b.tick();
    TEST_ASSERT_EQUAL(c.after, b.v().unmetered_draw_s);
  }
}

// How long the draw has lasted at the alert, with it confirmed at `at` seconds from noon.
int32_t alert_after(int32_t at, uint32_t quiet_s) {
  FakeNvs be;
  Bench   b(be);
  TEST_ASSERT_TRUE(b.cfg.set(Key::UnmeteredQuietS, quiet_s) == config::SetError::Ok);
  begin_draw(b);
  b.wall = 0;
  while (b.v().unmetered_draw != 1) b.tick();
  b.wall = kNoon + at - b.s;
  while (!b.active(AlertId::UnmeteredDraw) && b.v().unmetered_draw_s < 3000) b.tick();
  return b.v().unmetered_draw_s;
}

void test_night_limit_across_the_window() {
  constexpr int32_t kOne = 13 * 3600, kSix = 18 * 3600;
  TEST_ASSERT_EQUAL(300, alert_after(kOne - 100, 300));   // counts from its start, before 01:00
  TEST_ASSERT_EQUAL(600, alert_after(kOne - 600, 300));   // past the limit already at 01:00
  TEST_ASSERT_EQUAL(299, alert_after(kSix - 300, 299));   // the last second before 06:00
  TEST_ASSERT_EQUAL(1200, alert_after(kSix - 300, 300));  // too late: the day's limit
  TEST_ASSERT_EQUAL(1200, alert_after(kSix - 200, 300));
  TEST_ASSERT_EQUAL(60, alert_after(kOne + 60, 60));
  TEST_ASSERT_EQUAL(1200, alert_after(kOne + 60, 1800));  // `unmetered_alert_s` holds at all hours
}

// The one timer: neither the hydrant toggle nor an unknown spell counts at night.
void test_night_limit_leaves_out_hydrant_and_unknown() {
  FakeNvs be;
  Bench   b(be);
  begin_draw(b);
  while (b.v().unmetered_draw != 1) b.tick();
  b.wall = kNoon + 14 * 3600;
  b.run(250);
  b.m.hydrant(true, b.now());
  b.run(400);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.m.hydrant(false, b.now());
  b.run(200);
  b.in.pump_on = -1;
  b.run(200);
  b.in.pump_on = 1;
  b.tick();  // back from the gap: not counted
  b.run(99);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.run(1);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
}

void test_hydrant_suppresses_and_expires() {
  FakeNvs be;
  Bench   b(be);
  b.cfg.set(Key::HydrantExpireS, 3600);
  b.in.away = true;
  begin_draw(b);
  TEST_ASSERT_TRUE(b.m.hydrant(true, b.now()));
  TEST_ASSERT_EQUAL(1, b.v().hydrant);
  TEST_ASSERT_EQUAL(3600, b.v().hydrant_expires_s);
  b.in.away = false;
  b.run(3000);
  TEST_ASSERT_EQUAL(1, b.v().unmetered_draw);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  TEST_ASSERT_EQUAL(600, b.v().hydrant_expires_s);
  b.m.hydrant(true, b.now());  // starts again
  b.run(3599);
  TEST_ASSERT_EQUAL(1, b.v().hydrant);
  b.run(1);
  TEST_ASSERT_EQUAL(0, b.v().hydrant);
  TEST_ASSERT_EQUAL(-1, b.v().hydrant_expires_s);
  // The draw is still on, and has 20 minutes from here.
  b.run(1190);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.run(20);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  // Set late, it ends the alert.
  b.m.hydrant(true, b.now());
  b.tick();
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.m.hydrant(false, b.now());
  TEST_ASSERT_EQUAL(0, b.v().hydrant);
  TEST_ASSERT_EQUAL(0, be.writes);
}

void test_passive_decay_against_its_limit() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.fall = 0.3;
  b.run(200);
  TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
  b.run(300);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.3f, b.v().decay_psi_min);
  TEST_ASSERT_FALSE(b.active(AlertId::PressureDecay));  // no limit set
  b.cfg.set(Key::DecayRatePsiMin, 0.5);
  b.run(400);
  TEST_ASSERT_FALSE(b.active(AlertId::PressureDecay));
  b.fall = 0.8;
  b.run(700);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.8f, b.v().decay_psi_min);
  TEST_ASSERT_TRUE(b.active(AlertId::PressureDecay));
  // The pump comes on: no rate, and the alert waits for the next one.
  b.in.pump_on = 1;
  b.tick();
  TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
  TEST_ASSERT_TRUE(b.active(AlertId::PressureDecay));
  b.in.pump_on = 0;
  b.p1         = 50;
  b.fall       = 0;
  b.run(500);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0, b.v().decay_psi_min);
  TEST_ASSERT_FALSE(b.active(AlertId::PressureDecay));
  // A fast one doesn't wait for the whole span.
  b.in.pump_on = 1;
  b.tick();
  b.in.pump_on = 0;
  b.fall       = 5;
  b.run(120);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 5, b.v().decay_psi_min);
  TEST_ASSERT_TRUE(b.active(AlertId::PressureDecay));
}

void test_passive_decay_conditions() {
  FakeNvs be;
  Bench   b(be);
  b.cfg.set(Key::DecayRatePsiMin, 0.5);
  b.pressureValid(true);
  b.fall = 1;
  // Someone draws water: the pressure falls for up to 30 s before Droplet says so.
  b.run(60);
  b.flow = 2;
  b.fall = 8;
  b.run(200);
  TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
  TEST_ASSERT_FALSE(b.active(AlertId::PressureDecay));
  b.flow = 0;
  b.fall = 1;
  b.p1   = 50;
  for (int k = 0; k < 5; ++k) {
    b.p1 = 50;
    b.run(500);
    TEST_ASSERT_FALSE(std::isnan(b.v().decay_psi_min));
    auto was = b.in;
    if (k == 0) b.in.away = true;
    if (k == 1) b.in.valve_powered = false;
    if (k == 2) b.in.pump_on = -1;
    if (k == 3) b.pressureValid(false);
    if (k == 4) b.droplet = false;
    b.run(60);
    TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
    TEST_ASSERT_TRUE(b.active(AlertId::PressureDecay));
    b.in.away          = was.away;
    b.in.valve_powered = was.valve_powered;
    b.in.pump_on       = was.pump_on;
    b.pressureValid(true);
    b.droplet = true;
  }
}

void test_away_test_sets_then_uses_the_baseline() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.run(10);
  b.shutdown(0.01).run(2000);
  TEST_ASSERT_FALSE(b.v().away.have);
  b.run(5200);
  leaks::AwayTest a = b.v().away;
  TEST_ASSERT_TRUE(a.have);
  TEST_ASSERT_EQUAL(-1, a.exceeded);
  TEST_ASSERT_TRUE(std::isnan(a.baseline_psi_min));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.01f, a.rate_psi_min);
  b.start();
  a = b.v().away;
  TEST_ASSERT_INT_WITHIN(2, 7200 - 300, a.dur_s);
  TEST_ASSERT_TRUE(a.start_unix_s > kNoon + 300 && a.start_unix_s < kNoon + 330);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.01f, a.baseline_psi_min);
  TEST_ASSERT_EQUAL(0, a.exceeded);
  // The next, a little faster: inside the margin.
  b.shutdown(0.02).run(7200);
  TEST_ASSERT_EQUAL(0, b.v().away.exceeded);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.02f, b.v().away.rate_psi_min);
  b.start();
  TEST_ASSERT_FALSE(b.active(AlertId::AwayDecay));
  // And one well above it. The baseline doesn't move.
  b.shutdown(0.1).run(7200);
  a = b.v().away;
  TEST_ASSERT_EQUAL(1, a.exceeded);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.01f, a.baseline_psi_min);
  TEST_ASSERT_TRUE(b.active(AlertId::AwayDecay));
  b.start();
  TEST_ASSERT_FALSE(b.active(AlertId::AwayDecay));
  TEST_ASSERT_TRUE(b.reg.listed(AlertId::AwayDecay));
  TEST_ASSERT_EQUAL(1, b.v().away.exceeded);
  // Reset: learn again.
  TEST_ASSERT_TRUE(b.m.resetBaseline(b.now()));
  TEST_ASSERT_EQUAL(-1, b.v().away.exceeded);
  b.shutdown(0.03).run(7200);
  TEST_ASSERT_EQUAL(-1, b.v().away.exceeded);
  b.start();
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.03f, b.v().away.baseline_psi_min);
}

void test_away_test_ends_when_the_tank_is_empty_or_a_day_is_over() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.shutdown(0.01).run(3000);
  b.start();
  b.shutdown(1).run(86400);
  leaks::AwayTest a = b.v().away;
  TEST_ASSERT_EQUAL(1, a.exceeded);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 1, a.rate_psi_min);  // not averaged over the empty tank
  TEST_ASSERT_TRUE(b.active(AlertId::AwayDecay));
  b.start();
  b.shutdown(0.001).run(3 * 86400);
  a = b.v().away;
  TEST_ASSERT_EQUAL(86400, a.dur_s);
  TEST_ASSERT_EQUAL(0, a.exceeded);
  const int writes = be.writes;
  b.run(86400);
  TEST_ASSERT_EQUAL(writes, be.writes);
}

void test_an_emptied_tank_is_no_baseline() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.shutdown(1).run(5000);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 1, b.v().away.rate_psi_min);
  b.start();
  TEST_ASSERT_EQUAL(-1, b.v().away.exceeded);
  TEST_ASSERT_TRUE(std::isnan(b.v().away.baseline_psi_min));
}

void test_away_test_cut_short() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.shutdown(0.01).run(3000);
  b.start();
  const int32_t dur = b.v().away.dur_s;
  // Too short to count: the result before it stands.
  b.shutdown(0.01).run(1500);
  b.start();
  TEST_ASSERT_EQUAL(dur, b.v().away.dur_s);
  // The pump runs, so its breaker is on. Another test starts after it.
  b.shutdown(0.01).run(1500);
  b.in.pump_on = 1;
  b.run(60);
  b.in.pump_on = 0;
  b.run(2000);
  TEST_ASSERT_EQUAL(dur, b.v().away.dur_s);
  b.run(1000);
  TEST_ASSERT_INT_WITHIN(300, 2700, b.v().away.dur_s);
  b.start();
  // A fast fall counts however short it is.
  b.shutdown(1).run(700);
  b.in.pump_on = 1;
  b.tick();
  TEST_ASSERT_INT_WITHIN(5, 400, b.v().away.dur_s);
  TEST_ASSERT_EQUAL(1, b.v().away.exceeded);
  b.in.pump_on = 0;
  b.start();
  // P1 unknown for a moment, and then for too long.
  b.shutdown(0.01).run(3000);
  b.pressureValid(false);
  b.run(200);
  b.pressureValid(true);
  b.run(1000);
  TEST_ASSERT_INT_WITHIN(300, 3900, b.v().away.dur_s);
  b.pressureValid(false);
  b.run(400);
  TEST_ASSERT_INT_WITHIN(2, 3900, b.v().away.dur_s);
  b.pressureValid(true);
  b.run(1500);
  TEST_ASSERT_INT_WITHIN(2, 3900, b.v().away.dur_s);
  b.start();
  // Pressure up over a gap: the pump ran in it.
  b.shutdown(0.01).run(3300);
  b.in.pump_on = -1;
  b.run(100);
  b.p1 += 5;
  b.in.pump_on = 0;
  b.run(1000);
  TEST_ASSERT_INT_WITHIN(2, 3000, b.v().away.dur_s);
}

// A new P1 calibration looks like a short gap with a step in it.
void test_a_calibration_change_is_no_fall() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.shutdown(0.01).run(3000);
  b.start();
  b.shutdown(0.01).run(3900);
  b.in.pressure.p[0].slope = NAN;
  b.run(5);
  b.in.pressure.p[0].slope = 0;
  b.p1 -= 4;
  b.run(3000);
  TEST_ASSERT_EQUAL(0, b.v().away.exceeded);
  TEST_ASSERT_FALSE(b.reg.listed(AlertId::AwayDecay));
}

void test_away_test_needs_away_only_to_start() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  b.shutdown(0.01);
  b.in.away = false;
  b.run(5000);
  TEST_ASSERT_FALSE(b.v().away.have);
  b.in.away = true;
  b.run(1000);
  b.in.away = false;  // HA went offline
  b.run(3000);
  TEST_ASSERT_TRUE(b.v().away.have);
  // The pump unknown throughout: no test.
  FakeNvs be2;
  Bench   c(be2);
  c.pressureValid(true);
  c.in.pump_on = -1;
  c.shutdown(0.01).run(5000);
  TEST_ASSERT_FALSE(c.v().away.have);
}

void test_restart_in_the_middle() {
  FakeNvs be;
  {
    Bench b(be);
    b.pressureValid(true);
    b.shutdown(0.01).run(3000);
    b.start();
    TEST_ASSERT_EQUAL(1, be.writes);  // the baseline, at once
    b.shutdown(0.02).run(3 * 3600);
    b.m.hydrant(true, b.now());
    TEST_ASSERT_TRUE(b.m.flush(b.now()));
    TEST_ASSERT_TRUE(be.writes <= 5);
  }
  Bench b(be);
  const leaks::AwayTest a = b.v().away;
  TEST_ASSERT_TRUE(a.have);
  TEST_ASSERT_INT_WITHIN(5, 3 * 3600 - 300, a.dur_s);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.02f, a.rate_psi_min);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.01f, a.baseline_psi_min);
  TEST_ASSERT_EQUAL(0, a.exceeded);
  TEST_ASSERT_TRUE(a.start_unix_s > kNoon);
  // The system is still off: another test, and the toggle and the draw are gone.
  b.pressureValid(true);
  b.shutdown(0.1).run(1000);
  TEST_ASSERT_EQUAL(0, b.v().hydrant);
  TEST_ASSERT_EQUAL(a.dur_s, b.v().away.dur_s);
  b.run(3000);
  TEST_ASSERT_EQUAL(1, b.v().away.exceeded);

  // A draw starts again from its debounce, whatever ran before.
  FakeNvs be2;
  Bench   d(be2);
  d.pressureValid(true);
  d.in.pump_on = 1;
  d.run(10);
  TEST_ASSERT_EQUAL(-1, d.v().unmetered_draw);
  d.run(100);
  TEST_ASSERT_EQUAL(1, d.v().unmetered_draw);
}

void test_flash_failures() {
  FakeNvs be;
  Bench   b(be);
  b.pressureValid(true);
  be.fail_write = true;
  b.shutdown(0.01).run(3000);
  b.start();
  TEST_ASSERT_FALSE(b.m.flush(b.now()));
  TEST_ASSERT_FALSE(std::isnan(b.v().away.baseline_psi_min));
  be.fail_write = false;
  b.run(3000);
  TEST_ASSERT_EQUAL(0, be.writes);
  b.run(700);
  TEST_ASSERT_EQUAL(1, be.writes);
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  TEST_ASSERT_EQUAL(1, be.writes);  // nothing pending
  const auto good = be.data;

  // Unreadable at boot: no baseline is learned over it, and it's read later.
  be.fail_read = true;
  Bench c(be);
  c.pressureValid(true);
  c.shutdown(0.05).run(3000);
  c.start();
  TEST_ASSERT_TRUE(std::isnan(c.v().away.baseline_psi_min));
  TEST_ASSERT_FALSE(c.m.flush(c.now()));
  TEST_ASSERT_TRUE(good == be.data);
  be.fail_read = false;
  c.run(70);
  c.shutdown(0.05).run(3000);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.01f, c.v().away.baseline_psi_min);
  // A reset while it's unreadable wins over the record.
  be.fail_read = true;
  Bench r(be);
  TEST_ASSERT_FALSE(r.m.resetBaseline(r.now()));
  be.fail_read = false;
  TEST_ASSERT_TRUE(r.m.flush(r.now()));
  Bench r2(be);
  TEST_ASSERT_TRUE(r2.v().away.have);
  TEST_ASSERT_EQUAL(-1, r2.v().away.exceeded);
  TEST_ASSERT_TRUE(std::isnan(r2.v().away.baseline_psi_min));

  // Corrupt, or another size: dropped.
  be.data[leaks::Monitor::kKey][20] ^= 1;
  Bench x(be);
  TEST_ASSERT_FALSE(x.v().away.have);
  be.data[leaks::Monitor::kKey].resize(200);
  Bench y(be);
  TEST_ASSERT_FALSE(y.v().away.have);

  // The bench data reset takes all of it.
  be.data = good;
  Bench z(be);
  TEST_ASSERT_TRUE(z.v().away.have);
  TEST_ASSERT_TRUE(z.m.forget(z.now()));
  TEST_ASSERT_FALSE(z.v().away.have);
  Bench z2(be);
  TEST_ASSERT_FALSE(z2.v().away.have);
}

void test_features_off_and_back() {
  FakeNvs be;
  Bench   b(be);
  b.cfg.set(Key::DecayRatePsiMin, 0.5);
  begin_draw(b);
  b.run(1300);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  // `pump` off and back: the draw is still on, so its alert returns.
  b.feature(Feature::Pump, FeatureMode::Off);
  TEST_ASSERT_FALSE(b.reg.listed(AlertId::UnmeteredDraw));
  b.run(10);
  TEST_ASSERT_FALSE(b.reg.listed(AlertId::UnmeteredDraw));
  TEST_ASSERT_EQUAL(1, b.v().unmetered_draw);  // DI 4 stands in
  b.feature(Feature::Pump, FeatureMode::On);
  b.run(2);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
  // Off and on between two ticks.
  b.feature(Feature::Pump, FeatureMode::Off);
  b.feature(Feature::Pump, FeatureMode::On);
  b.tick();
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));

  b.m.hydrant(true, b.now());
  b.feature(Feature::Droplet, FeatureMode::Off);
  TEST_ASSERT_EQUAL(-1, b.v().hydrant);
  TEST_ASSERT_EQUAL(-1, b.v().unmetered_draw);
  TEST_ASSERT_FALSE(b.m.hydrant(true, b.now()));
  b.feature(Feature::Droplet, FeatureMode::On);
  b.tick();
  TEST_ASSERT_EQUAL(0, b.v().hydrant);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));

  b.in.pump_on = 0;
  b.fall       = 1;
  b.run(600);
  TEST_ASSERT_TRUE(b.active(AlertId::PressureDecay));
  b.feature(Feature::Pressure, FeatureMode::Off);
  TEST_ASSERT_FALSE(b.reg.listed(AlertId::PressureDecay));
  TEST_ASSERT_TRUE(std::isnan(b.v().decay_psi_min));
  b.feature(Feature::Pressure, FeatureMode::On);
  b.tick();
  TEST_ASSERT_FALSE(b.active(AlertId::PressureDecay));

  // `pressure` going off ends an away test, whose result is there when it's back.
  b.p1 = 50;
  b.shutdown(0.01).run(3000);
  b.feature(Feature::Pressure, FeatureMode::Off);
  TEST_ASSERT_FALSE(b.v().away.have);
  b.feature(Feature::Droplet, FeatureMode::Off);
  const int writes = be.writes;
  b.m.stop(b.now());
  b.feature(Feature::Pressure, FeatureMode::On);
  TEST_ASSERT_INT_WITHIN(2, 2700, b.v().away.dur_s);
  TEST_ASSERT_TRUE(b.m.flush(b.now()));
  TEST_ASSERT_TRUE(be.writes - writes <= 1);
}

void test_millis_wrap() {
  FakeNvs be;
  Bench   b(be);
  b.ms = UINT32_MAX - 600000;
  begin_draw(b);
  b.m.hydrant(true, b.now());
  b.run(1000);
  TEST_ASSERT_TRUE(b.ms < 1000000);
  TEST_ASSERT_EQUAL(1, b.v().hydrant);
  b.m.hydrant(false, b.now());
  b.run(1190);
  TEST_ASSERT_FALSE(b.active(AlertId::UnmeteredDraw));
  b.run(20);
  TEST_ASSERT_TRUE(b.active(AlertId::UnmeteredDraw));
}

void test_show_fits() {
  leaks::View v;
  char        line[100];
  size_t      n = 0;
  while (leaks::show(v, n, line, sizeof line)) ++n;
  TEST_ASSERT_EQUAL(3, n);
  v.unmetered_draw = v.hydrant = 1;
  v.unmetered_draw_s = v.hydrant_expires_s = 1000000;
  v.away = leaks::AwayTest{true, kNoon, 86400, -100.55f, -10.5555f, 10.5555f, -1};
  for (size_t i = 0; i < n; ++i) {
    leaks::show(v, i, line, sizeof line);
    TEST_ASSERT_LESS_THAN(sizeof line - 1, std::strlen(line));
  }
}

// --- through the controller -------------------------------------------------------------

namespace {
struct Unit {
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl{cfg, nvs, reg};
  uint32_t               ms = 0;
  double                 p1 = 50, fall = 0;
  uint8_t                levels = controller::kDiNotReady | controller::kDiBranch;

  Unit() {
    cfg.setFeature(Feature::Pressure, FeatureMode::Observe);
    ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  }
  clock::Now now() const { return clock::Now{ms / 1000, kNoon + ms / 1000, ms}; }
  void       run(uint32_t s) {
    for (uint32_t i = 0; i < s * 2; ++i) {
      ms += 500;
      p1 -= fall / 120;
      ctl.tick(controller::DiFrame{levels, 0xFF}, now());
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = 0xFF;
      f.mv[0] = f.mv[1] = static_cast<uint16_t>((0.1 + 0.8 * p1 / 100) * 5000 + (ms / 500) % 3);
      f.mv[2] = 5000;
      ctl.analogFrame(f);
      ctl.featureTick(ms, now());
    }
  }
};
}  // namespace

void test_controller_wiring() {
  Unit u;
  u.run(5);
  // The hydrant toggle needs `droplet`.
  interlock::CmdResult r = u.ctl.hydrantCommand(true, u.now());
  TEST_ASSERT_TRUE(r.result == interlock::Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("disabled", r.reason);
  u.ctl.setFeature(Feature::Droplet, FeatureMode::Observe, u.now());
  TEST_ASSERT_TRUE(u.ctl.hydrantCommand(false, u.now()).result == interlock::Result::Ignored);
  TEST_ASSERT_TRUE(u.ctl.hydrantCommand(true, u.now()).result == interlock::Result::Accepted);
  TEST_ASSERT_TRUE(u.ctl.hydrantCommand(true, u.now()).result == interlock::Result::Accepted);
  TEST_ASSERT_EQUAL(1, u.ctl.snapshot(u.now()).leaks.hydrant);
  u.ctl.setFeature(Feature::Droplet, FeatureMode::Off, u.now());
  TEST_ASSERT_EQUAL(-1, u.ctl.snapshot(u.now()).leaks.hydrant);
  // The system is off from the start. At home there's no test, and while away there is: DI 4 still
  // says the pump is off, and P1 still reads.
  u.fall = 0.05;
  u.run(2400);
  TEST_ASSERT_FALSE(u.ctl.snapshot(u.now()).leaks.away.have);
  u.ctl.setAway(true);
  u.run(2400);
  leaks::AwayTest a = u.ctl.snapshot(u.now()).leaks.away;
  TEST_ASSERT_TRUE(a.have);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.05f, a.rate_psi_min);
  // The system on ends it, and it's the baseline.
  u.ctl.systemCommand(interlock::SystemCmd::On, u.now());
  u.run(2);
  a = u.ctl.snapshot(u.now()).leaks.away;
  TEST_ASSERT_EQUAL(0, a.exceeded);
  TEST_ASSERT_EQUAL(1, u.nvs.data.count(leaks::Monitor::kKey));
  TEST_ASSERT_TRUE(u.ctl.resetBaseline(controller::Baseline::AwayDecay, u.now()).result ==
                   interlock::Result::Accepted);
  TEST_ASSERT_EQUAL(-1, u.ctl.snapshot(u.now()).leaks.away.exceeded);
  TEST_ASSERT_TRUE(u.ctl.benchDataReset(u.now()));
  TEST_ASSERT_FALSE(u.ctl.snapshot(u.now()).leaks.away.have);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unknown_until_told);
  RUN_TEST(test_draw_needs_a_message_after_the_debounce);
  RUN_TEST(test_long_draw_escalates_once);
  RUN_TEST(test_unknown_is_never_no_flow_or_pump_off);
  RUN_TEST(test_draw_goes_on_over_a_short_gap);
  RUN_TEST(test_quiet_hours_and_away);
  RUN_TEST(test_night_limit_across_the_window);
  RUN_TEST(test_night_limit_leaves_out_hydrant_and_unknown);
  RUN_TEST(test_hydrant_suppresses_and_expires);
  RUN_TEST(test_passive_decay_against_its_limit);
  RUN_TEST(test_passive_decay_conditions);
  RUN_TEST(test_away_test_sets_then_uses_the_baseline);
  RUN_TEST(test_away_test_ends_when_the_tank_is_empty_or_a_day_is_over);
  RUN_TEST(test_an_emptied_tank_is_no_baseline);
  RUN_TEST(test_away_test_cut_short);
  RUN_TEST(test_a_calibration_change_is_no_fall);
  RUN_TEST(test_away_test_needs_away_only_to_start);
  RUN_TEST(test_restart_in_the_middle);
  RUN_TEST(test_flash_failures);
  RUN_TEST(test_features_off_and_back);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_show_fits);
  RUN_TEST(test_controller_wiring);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-17: the commissioning hooks (FR-C4) with simulated inputs, alone and through logic/controller.

#include <unity.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "logic/commission.h"
#include "logic/controller.h"

using namespace aqualink;
using commission::Drawdown;
using commission::Hook;
using config::Feature;
using config::FeatureMode;
using config::Key;

void setUp() {}
void tearDown() {}

namespace {

// A tank, a pump and a Droplet that reports every `every` seconds. Ticked at 2 Hz.
struct Bench {
  Drawdown         d;
  Drawdown::Inputs in;
  uint32_t         every = 30;
  float            gpm   = 2;
  double           gal   = 0;  // since Droplet's last message
  uint32_t         last  = 0;

  explicit Bench(uint32_t t0 = 1000) {
    in.t_ms = last            = t0;
    in.pump_on                = 0;
    in.p1_psi                 = 60;
    in.droplet.fresh          = 1;
    in.droplet.flow_gpm       = gpm;
    in.droplet.interval.seq   = 7;  // from before
    in.droplet.interval.dur_s = 30;
  }
  void tick() {
    in.t_ms += 500;
    gal += gpm / 120;
    if (in.t_ms - last >= every * 1000) message();
    d.tick(in);
  }
  void message(double joined_gal = 0, uint32_t joined_ms = 0) {
    droplet::Interval& iv = in.droplet.interval;
    const uint32_t     ms = in.t_ms - last + joined_ms;
    ++iv.seq;
    iv.dur_s    = static_cast<float>(ms) / 1000;
    iv.flow_gpm = static_cast<float>((gal + joined_gal) / (ms / 60000.0));
    in.droplet.flow_gpm = iv.flow_gpm;
    last                = in.t_ms;
    gal                 = 0;
  }
  void run(uint32_t s) {
    for (uint32_t i = 0; i < s * 2; ++i) tick();
  }
  void pump(int8_t on, float p1) {
    in.pump_on = on;
    in.p1_psi  = p1;
  }
  std::string line(size_t i) const {
    char b[120] = "";
    return commission::show_drawdown(d, i, b, sizeof b) ? b : "";
  }
};

}  // namespace

void test_drawdown() {
  for (uint32_t t0 : {1000u, 0u - 200000u}) {  // and over the clock's wrap
    Bench b(t0);
    TEST_ASSERT_EQUAL_STRING("none measured since boot", b.line(0).c_str());
    TEST_ASSERT_EQUAL_STRING("", b.line(1).c_str());
    b.run(100);
    b.d.start();
    b.run(100);
    TEST_ASSERT_TRUE(b.d.state() == Drawdown::State::Waiting);  // a stop it didn't see
    b.pump(1, 40);
    b.run(77);
    b.pump(0, 60);
    b.run(1);
    TEST_ASSERT_TRUE(b.d.state() == Drawdown::State::Measuring);
    b.run(202);
    TEST_ASSERT_TRUE(b.line(1).find("measuring: ") == 0);
    b.pump(1, 40.5f);
    b.run(1);
    TEST_ASSERT_FALSE(b.d.result().have);  // the interval the start is in isn't over
    b.run(31);
    TEST_ASSERT_TRUE(b.d.result().have);
    TEST_ASSERT_TRUE(b.d.state() == Drawdown::State::Idle);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 2 * 203 / 60.0f, b.d.result().gal);
    TEST_ASSERT_EQUAL(203, b.d.result().dur_s);
    TEST_ASSERT_EQUAL_FLOAT(60, b.d.result().p1_stop_psi);
    TEST_ASSERT_EQUAL_FLOAT(40.5f, b.d.result().p1_start_psi);
    TEST_ASSERT_EQUAL_STRING("gal=6.77 dur_s=203 p1=60.0 to 40.5 psi", b.line(0).c_str());
    // Once: a later cycle changes nothing until it's asked for.
    b.pump(0, 60);
    b.run(100);
    b.pump(1, 40);
    b.run(60);
    TEST_ASSERT_EQUAL(203, b.d.result().dur_s);
    // Again, long after.
    b.d.start();
    b.run(20);
    b.pump(0, 60);
    b.run(50);
    b.pump(1, 40);
    b.run(60);
    TEST_ASSERT_EQUAL(50, b.d.result().dur_s);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 2 * 50 / 60.0f, b.d.result().gal);
  }
}

// No draw at all between the two: a tank that empties by itself says 0 gal.
void test_drawdown_of_nothing() {
  Bench b;
  b.d.start();
  b.gpm = 0;
  b.pump(1, 40);
  b.run(60);
  b.pump(0, 60);
  b.run(500);
  b.pump(1, 40);
  b.run(60);
  TEST_ASSERT_TRUE(b.d.result().have);
  TEST_ASSERT_EQUAL_FLOAT(0, b.d.result().gal);
}

// Two messages held up on the way are one interval to comms/droplet, which reports it again, longer.
void test_drawdown_with_joined_intervals() {
  Bench b;
  b.every = 5;
  b.d.start();
  b.pump(1, 40);
  b.run(20);
  b.pump(0, 60);
  b.run(47);
  const double   gal = b.in.droplet.interval.flow_gpm * b.in.droplet.interval.dur_s / 60;
  const uint32_t dur = static_cast<uint32_t>(b.in.droplet.interval.dur_s * 1000);
  while (b.in.t_ms - b.last != 1000) b.tick();
  const double before = b.in.droplet.interval.flow_gpm * b.in.droplet.interval.dur_s / 60;
  TEST_ASSERT_FLOAT_WITHIN(0.001, gal, before);
  b.message(before, dur);
  b.run(60);
  b.pump(1, 40);
  b.run(20);
  TEST_ASSERT_TRUE(b.d.result().have);
  TEST_ASSERT_FLOAT_WITHIN(0.06f, 2 * static_cast<float>(b.d.result().dur_s) / 60, b.d.result().gal);
}

void test_drawdown_spoiled() {
  struct Case {
    const char* why;
    void (*spoil)(Bench&);
    void (*mend)(Bench&);
  };
  const Case cases[] = {
      {"the pump's state is unknown", [](Bench& b) { b.in.pump_on = -1; },
       [](Bench& b) { b.in.pump_on = 0; }},
      {"Droplet has no fresh reading", [](Bench& b) { b.in.droplet.fresh = 0; },
       [](Bench& b) { b.in.droplet.fresh = 1; }},
      {"Droplet's flow is unknown", [](Bench& b) { b.in.droplet.flow_gpm = NAN; },
       [](Bench& b) { b.in.droplet.flow_gpm = 1; }},
      {"hydrant toggle or unmetered draw", [](Bench& b) { b.in.spoiled = true; },
       [](Bench& b) { b.in.spoiled = false; }},
      {"a Droplet volume was missed", [](Bench& b) { b.every = 60; b.run(35); b.last += 10000; b.run(40); },
       [](Bench& b) { b.every = 30; }},
  };
  for (const Case& c : cases) {
    Bench b;
    b.d.start();
    b.pump(1, 40);
    b.run(60);
    b.pump(0, 60);
    b.run(60);
    TEST_ASSERT_TRUE(b.d.state() == Drawdown::State::Measuring);
    c.spoil(b);
    b.run(2);
    TEST_ASSERT_TRUE(b.d.state() == Drawdown::State::Waiting);
    TEST_ASSERT_TRUE_MESSAGE(b.line(1).find(c.why) != std::string::npos, b.line(1).c_str());
    c.mend(b);
    b.run(100);
    b.pump(1, 40);
    b.run(100);
    TEST_ASSERT_FALSE(b.d.result().have);  // not from the middle of one
    b.pump(0, 60);
    b.run(100);
    b.pump(1, 40);
    b.run(100);
    TEST_ASSERT_TRUE(b.d.result().have);  // the next whole one
    TEST_ASSERT_EQUAL(100, b.d.result().dur_s);
  }
}

// ---------------------------------------------------------------- through the controller

namespace {

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    const auto it = data.find(key);
    *len          = it == data.end() ? 0 : it->second.size();
    if (*len == 0 || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t n) override {
    data[key].assign(d, d + n);
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

struct Unit {
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl{cfg, nvs, reg};
  uint32_t               ms = 1000, last_msg = 0;
  double                 p1 = 50, fall = 0;  // psi a minute
  float                  amps = 0;
  bool                   away = false;

  Unit() {
    ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
    const config::Change c[] = {{Key::PumpOnA, 3.0}, {Key::PumpOffA, 2.0}};
    TEST_ASSERT_TRUE(ctl.configCommand(c, 2).result == interlock::Result::Accepted);
    ctl.dropletLink(1);
  }
  clock::Now now() const { return clock::Now{ms / 1000, 1800032400 + ms / 1000, ms}; }
  void       on() {
    for (Feature f : {Feature::Pressure, Feature::Pump, Feature::Droplet}) {
      ctl.setFeature(f, FeatureMode::On, now());
    }
  }
  void droplet_message(droplet::Kind k, float ml) {
    droplet::Message m;
    m.kind      = k;
    m.link      = 1;
    m.t_ms      = ms;
    m.volume_ml = ml;
    m.flow_lpm  = ml;
    ctl.dropletMessage(m, now());
  }
  void run(double s) {
    for (int i = 0, n = static_cast<int>(std::lround(s * 25)); i < n; ++i) {
      ms += 40;
      p1 -= fall / 60 / 25;
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = 0xFF;
      f.mv[0] = f.mv[1] = static_cast<uint16_t>(std::lround((0.1 + 0.8 * p1 / 100) * 5000));
      f.mv[2] = 5000;
      f.mv[3] = static_cast<uint16_t>(std::lround((amps + (i % 2 ? 0.02f : 0)) * 473.0f));
      ctl.analogFrame(f);
      if (ms % 480 >= 40) continue;
      if (ms - last_msg >= 10000) {  // 1 gal a minute
        droplet_message(droplet::Kind::State, static_cast<float>((ms - last_msg) * 3785.41 / 60000));
        last_msg = ms;
      }
      droplet_message(droplet::Kind::Online, 0);
      ctl.tick(controller::DiFrame{0, 0xFF}, now());
      ctl.setAway(away);
      ctl.featureTick(ms, now());
    }
  }
  void cycle() {
    amps = 18;
    run(0.4);
    amps = 8;
    run(40);
    amps = 0;
    run(120);
  }
  std::string line(Hook h, size_t i) {
    char b[120] = "";
    return ctl.commissionShow(h, i, b, sizeof b) ? b : "";
  }
  bool has(Hook h, size_t i, const char* what) { return line(h, i).find(what) != std::string::npos; }
};

}  // namespace

void test_hooks_need_their_feature() {
  Unit u;
  for (Hook h : {Hook::Pump, Hook::Drawdown, Hook::Decay}) {
    const auto r = u.ctl.commissionStart(h, u.now());
    TEST_ASSERT_TRUE(r.result == interlock::Result::Rejected);
    TEST_ASSERT_EQUAL_STRING("disabled", r.reason);
    TEST_ASSERT_EQUAL_STRING("not measured: its feature is off", u.line(h, 0).c_str());
    TEST_ASSERT_EQUAL_STRING("", u.line(h, 1).c_str());
  }
}

void test_pump_hook() {
  Unit u;
  u.on();
  u.run(5);
  TEST_ASSERT_EQUAL_STRING("learning: 0 of 10 healthy cycles", u.line(Hook::Pump, 0).c_str());
  TEST_ASSERT_TRUE(u.has(Hook::Pump, 1, "no profile held"));
  for (int i = 0; i < 10; ++i) u.cycle();
  TEST_ASSERT_TRUE_MESSAGE(u.has(Hook::Pump, 0, "steady=8.0"), u.line(Hook::Pump, 0).c_str());
  TEST_ASSERT_TRUE(u.has(Hook::Pump, 0, "surge_ms=400"));
  TEST_ASSERT_EQUAL_STRING("last start: ms:A", u.line(Hook::Pump, 1).c_str());
  TEST_ASSERT_TRUE(u.line(Hook::Pump, 2).find("0:18.0") == 0);
  size_t n = 0;
  for (std::string s = u.line(Hook::Pump, 0); !s.empty(); s = u.line(Hook::Pump, ++n)) {
    TEST_ASSERT_LESS_THAN(119, s.size());
  }
  TEST_ASSERT_EQUAL(2 + 5, n);  // 50 samples, ten to a line
  // Afresh: the next ten cycles set it.
  TEST_ASSERT_TRUE(u.ctl.commissionStart(Hook::Pump, u.now()).result == interlock::Result::Accepted);
  u.run(1);
  TEST_ASSERT_TRUE(u.has(Hook::Pump, 0, "learning: 0 of 10"));
  for (int i = 0; i < 10; ++i) u.cycle();
  TEST_ASSERT_TRUE(u.has(Hook::Pump, 0, "steady=8.0"));
}

void test_drawdown_hook() {
  Unit u;
  u.on();
  u.run(30);
  TEST_ASSERT_TRUE(u.ctl.commissionStart(Hook::Drawdown, u.now()).result == interlock::Result::Accepted);
  u.cycle();
  TEST_ASSERT_TRUE_MESSAGE(u.has(Hook::Drawdown, 1, "measuring"), u.line(Hook::Drawdown, 1).c_str());
  u.cycle();
  TEST_ASSERT_TRUE_MESSAGE(u.has(Hook::Drawdown, 0, "gal=2.0") || u.has(Hook::Drawdown, 0, "gal=1.9"),
                           u.line(Hook::Drawdown, 0).c_str());
  TEST_ASSERT_TRUE(u.has(Hook::Drawdown, 0, "p1=50.0 to 50.0"));
  // Droplet going off ends one in progress, and the hydrant toggle spoils it.
  u.ctl.commissionStart(Hook::Drawdown, u.now());
  u.cycle();
  TEST_ASSERT_TRUE(u.ctl.hydrantCommand(true, u.now()).result == interlock::Result::Accepted);
  u.run(1);
  TEST_ASSERT_TRUE(u.has(Hook::Drawdown, 1, "hydrant"));
  u.ctl.setFeature(Feature::Droplet, FeatureMode::Off, u.now());
  u.ctl.setFeature(Feature::Droplet, FeatureMode::On, u.now());
  TEST_ASSERT_TRUE(u.has(Hook::Drawdown, 1, "stopped: droplet went off"));
}

void test_decay_hook() {
  Unit u;
  u.on();
  u.run(20);
  TEST_ASSERT_TRUE(u.has(Hook::Decay, 0, "no baseline: needs an away test of 30 min"));
  TEST_ASSERT_EQUAL_STRING("away test: none yet", u.line(Hook::Decay, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("", u.line(Hook::Decay, 2).c_str());
  // Away with the system off, for over 30 minutes; then someone comes home and the pump runs.
  u.ctl.systemCommand(interlock::SystemCmd::Off, u.now());
  u.away = true;
  u.fall = 0.1;
  u.run(2400);
  u.amps = 8;
  u.run(3);
  TEST_ASSERT_TRUE_MESSAGE(u.has(Hook::Decay, 0, "baseline=0."), u.line(Hook::Decay, 0).c_str());
  TEST_ASSERT_TRUE(u.has(Hook::Decay, 1, "away test: dur_s="));
  TEST_ASSERT_TRUE(u.ctl.commissionStart(Hook::Decay, u.now()).result == interlock::Result::Accepted);
  TEST_ASSERT_TRUE(u.has(Hook::Decay, 0, "no baseline"));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_drawdown);
  RUN_TEST(test_drawdown_of_nothing);
  RUN_TEST(test_drawdown_with_joined_intervals);
  RUN_TEST(test_drawdown_spoiled);
  RUN_TEST(test_hooks_need_their_feature);
  RUN_TEST(test_pump_hook);
  RUN_TEST(test_drawdown_hook);
  RUN_TEST(test_decay_hook);
  return UNITY_END();
}

// SPDX-License-Identifier: MIT
//
// FW-13: Droplet ingest. Every payload here is made up. The shapes and the cadence are Droplet's: 5 s
// while water flows, 30 s when idle, `health` each second, noise either side of zero.

#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "comms/droplet.h"
#include "comms/payloads.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/sim_plant.h"
#include "sensors/analog.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using droplet::Kind;
using droplet::Message;

namespace {

constexpr const char* kPrefix = config::kDefaultDropletPrefix;
constexpr const char* kState  = "droplet-49B0/state";
constexpr const char* kHealth = "droplet-49B0/health";

bool read(const char* topic, const char* p, Message* m, bool retained = false) {
  return droplet::parse(kPrefix, topic, reinterpret_cast<const uint8_t*>(p), std::strlen(p), retained, m);
}

std::string payload(double ml, double lpm) {
  char b[160];
  std::snprintf(b, sizeof b,
                "{\"server\":\"Connected\",\"signal\":\"Strong Signal\",\"volume\":%.4f,\"flow\":%.4f}",
                ml, lpm);
  return b;
}

// One Monitor on the logic tick (500 ms), with `health` every second.
struct Rig {
  config::Config   cfg;
  droplet::Monitor m{cfg};
  uint32_t         t = 0;
  uint32_t         link = 1;
  bool             health = true;
  droplet::Inputs  in;

  explicit Rig(uint32_t start = 0) : t(start) {
    in.dp_psi = 1.5f;
    in.p1_slope = in.p2_slope = -0.06f;
    m.link(link);
  }
  clock::Now now() const { return clock::Now{t / 1000, 1800000000 + t / 1000}; }
  void       send(const char* topic, const std::string& p, bool retained = false) {
    Message x;
    if (!read(topic, p.c_str(), &x, retained)) return;
    x.link = link;
    x.t_ms = t;
    m.message(x, now());
  }
  void state(double ml, double lpm) { send(kState, payload(ml, lpm)); }
  void tick() {
    in.t_ms = t;
    m.tick(in, now());
  }
  void run_ms(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i += 500) {
      t += 500;
      if (health && t % 1000 < 500) send(kHealth, "online");
      tick();
    }
  }
  // `ms` later, a message: its volume is what `gpm` delivers in that time.
  void flow(double gpm, uint32_t ms = 5000) {
    run_ms(ms);
    state(gpm * 3785.4118 * ms / 60000, gpm * 3.7854);
    tick();
  }
  droplet::View v() const { return m.view(); }
};

void expect_unknown(const droplet::View& v, int fresh) {
  TEST_ASSERT_EQUAL(fresh, v.fresh);
  TEST_ASSERT_TRUE(std::isnan(v.flow_gpm));
  TEST_ASSERT_FALSE(v.flow_gpm == 0);  // unknown is never "no flow"
}

class FakeNvs : public storage::Backend {
 public:
  bool read(const char*, uint8_t*, size_t, size_t* len) override {
    *len = 0;
    return false;
  }
  bool write(const char*, const uint8_t*, size_t) override { return true; }
  bool erase(const char*) override { return true; }
};

}  // namespace

void setUp() {}
void tearDown() {}

// --- parsing ------------------------------------------------------------------------------

void test_parse() {
  Message m;
  TEST_ASSERT_TRUE(read(kState, payload(-12.5, 0).c_str(), &m));
  TEST_ASSERT_TRUE(m.kind == Kind::State);
  TEST_ASSERT_EQUAL_FLOAT(-12.5f, m.volume_ml);
  TEST_ASSERT_TRUE(read(kState, "{\"volume\":958,\"flow\":4.91}", &m));
  TEST_ASSERT_TRUE(m.kind == Kind::State);
  TEST_ASSERT_EQUAL_FLOAT(4.91f, m.flow_lpm);
  TEST_ASSERT_TRUE(read(kHealth, "online", &m));
  TEST_ASSERT_TRUE(m.kind == Kind::Online);
  TEST_ASSERT_TRUE(read(kHealth, "offline", &m));
  TEST_ASSERT_TRUE(m.kind == Kind::Offline);
}

void test_parse_rejects() {
  Message m;
  for (const char* p : {"", "{", "null", "[]", "12", "{\"flow\":1.0}", "{\"volume\":null}",
                        "{\"volume\":\"958\"}", "{\"volume\":true}", "{\"volume\":1e30}",
                        "{\"volume\":958,\"flow\":", "{\"volume\":NaN}"}) {
    TEST_ASSERT_TRUE_MESSAGE(read(kState, p, &m), p);
    TEST_ASSERT_TRUE_MESSAGE(m.kind == Kind::Bad, p);
  }
  // Too long, whatever it says. It isn't read: the pointer may be null.
  std::string big = payload(100, 1);
  big.append(droplet::kMaxPayload, ' ');
  TEST_ASSERT_TRUE(read(kState, big.c_str(), &m));
  TEST_ASSERT_TRUE(m.kind == Kind::Bad);
  TEST_ASSERT_TRUE(droplet::parse(kPrefix, kState, nullptr, 5000, false, &m));
  TEST_ASSERT_TRUE(m.kind == Kind::Bad);
  TEST_ASSERT_FALSE(droplet::parse(kPrefix, kHealth, nullptr, 5000, false, &m));
  for (const char* p : {"", "Online", "online ", "onlin", "{}"}) {
    TEST_ASSERT_FALSE_MESSAGE(read(kHealth, p, &m), p);
  }
  // Retained: its age is unknown.
  TEST_ASSERT_FALSE(read(kState, payload(100, 1).c_str(), &m, true));
  TEST_ASSERT_FALSE(read(kHealth, "online", &m, true));
  for (const char* t : {"droplet-49B0/leak", "droplet-49B0", "droplet-49B0/state/x", "droplet-49B/state",
                        "droplet-49B00/state", "aqualink/aqualink/cmd/uv", ""}) {
    TEST_ASSERT_FALSE_MESSAGE(droplet::is_topic(kPrefix, t), t);
    TEST_ASSERT_FALSE_MESSAGE(read(t, payload(100, 1).c_str(), &m), t);
  }
  TEST_ASSERT_TRUE(droplet::is_topic(kPrefix, kState));
  TEST_ASSERT_TRUE(droplet::is_topic(kPrefix, kHealth));
}

// FR-FL1: the prefix is a setting.
void test_another_prefix() {
  const std::string p = payload(100, 1);
  auto takes = [&p](const char* prefix, const char* topic) {
    Message    m;
    const bool ok = droplet::parse(prefix, topic, reinterpret_cast<const uint8_t*>(p.data()),
                                   p.size(), false, &m);
    TEST_ASSERT_EQUAL(ok, droplet::is_topic(prefix, topic) && std::strstr(topic, "state"));
    return ok;
  };
  TEST_ASSERT_TRUE(takes("droplet-12CD", "droplet-12CD/state"));
  TEST_ASSERT_TRUE(droplet::is_topic("droplet-12CD", "droplet-12CD/health"));
  TEST_ASSERT_FALSE(takes("droplet-12CD", kState));  // the one just given up
  TEST_ASSERT_FALSE(takes("droplet-12CD", "droplet-12cd/state"));
  TEST_ASSERT_FALSE(takes("droplet", kState));
  TEST_ASSERT_FALSE(takes(kState, kState));
  TEST_ASSERT_FALSE(takes("", "/state"));
  const std::string longest(config::kDropletPrefixMax, 'x');
  TEST_ASSERT_TRUE(takes(longest.c_str(), (longest + "/state").c_str()));
}

// --- derived flow -------------------------------------------------------------------------

// FR-FL3: `flow` read 4.91 L/min, then 0.00, with 958 mL delivered in the 15 s between.
void test_documented_case() {
  Rig r;
  r.run_ms(5000);
  r.state(400, 4.91);
  r.tick();
  expect_unknown(r.v(), 1);  // fresh, but nothing says when its volume began
  TEST_ASSERT_EQUAL(0, r.v().interval.seq);
  r.run_ms(15000);
  r.state(958, 0.0);
  r.tick();
  const auto v = r.v();
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.012f, v.flow_gpm);  // 0.958 L in 15 s is 3.83 L/min
  TEST_ASSERT_EQUAL(1, v.interval.seq);
  TEST_ASSERT_EQUAL_FLOAT(15, v.interval.dur_s);
  TEST_ASSERT_EQUAL_FLOAT(v.flow_gpm, v.interval.flow_gpm);
  TEST_ASSERT_EQUAL_INT64(r.now().unix_s, v.interval.end_unix_s);
  TEST_ASSERT_EQUAL_FLOAT(1.5f, v.interval.dp_mean_psi);
  TEST_ASSERT_TRUE(v.interval.qualifying);
}

// FR-FL4: noise reads as exactly 0, negative deltas included. The interval keeps what was measured.
void test_idle_noise_is_zero() {
  Rig r;
  r.run_ms(1000);
  r.state(3, 0);
  uint32_t seq = 0;
  for (double ml : {14.0, -15.5, 0.0, -31.0, 45.0, -0.04, 21.0}) {
    r.run_ms(30000);
    r.state(ml, 0);
    r.tick();
    const auto v = r.v();
    TEST_ASSERT_EQUAL(1, v.fresh);
    TEST_ASSERT_TRUE(v.flow_gpm == 0);
    TEST_ASSERT_FALSE(std::signbit(v.flow_gpm));
    TEST_ASSERT_EQUAL(++seq, v.interval.seq);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, static_cast<float>(ml / 3785.4118 * 2), v.interval.flow_gpm);
    TEST_ASSERT_FALSE(v.interval.qualifying);
  }
  // The deadband is a setting, and follows a change at once.
  r.flow(0.08, 30000);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.08f, r.v().flow_gpm);
  r.cfg.set(config::Key::FlowDeadbandGpm, 0.1);
  r.tick();
  TEST_ASSERT_TRUE(r.v().flow_gpm == 0);
}

// --- freshness ----------------------------------------------------------------------------

void test_nothing_received_is_unknown() {
  Rig r;
  r.health = false;
  r.run_ms(120000);
  expect_unknown(r.v(), -1);
  TEST_ASSERT_EQUAL(-1, r.v().state_age_s);
  TEST_ASSERT_EQUAL(-1, r.v().health_age_s);
}

void test_health_goes_stale() {
  Rig r;
  r.flow(2);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  r.health = false;
  r.run_ms(4500);
  TEST_ASSERT_EQUAL(1, r.v().fresh);
  r.run_ms(2000);
  expect_unknown(r.v(), 0);
  TEST_ASSERT_EQUAL(1, r.v().interval.seq);  // the last interval stays
  // `state` alone doesn't make it fresh.
  r.state(600, 7.5);
  r.tick();
  expect_unknown(r.v(), 0);
  // Back: fresh at once, but the flow from before doesn't return with it.
  r.health = true;
  r.run_ms(1000);
  expect_unknown(r.v(), 1);
  r.flow(2);  // starts the next interval
  expect_unknown(r.v(), 1);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  TEST_ASSERT_EQUAL(2, r.v().interval.seq);
}

void test_state_goes_stale() {
  Rig r;
  r.flow(2);
  r.flow(2);
  r.run_ms(45000);
  TEST_ASSERT_EQUAL(1, r.v().fresh);
  TEST_ASSERT_EQUAL(45, r.v().state_age_s);
  r.run_ms(500);
  expect_unknown(r.v(), 0);
  r.flow(2);  // messages were missed: its volume isn't over the 50 s
  expect_unknown(r.v(), 1);
  TEST_ASSERT_EQUAL(1, r.v().interval.seq);
  // Only one of the two ever came.
  Rig h;
  h.run_ms(44000);
  expect_unknown(h.v(), -1);
  h.run_ms(4000);
  expect_unknown(h.v(), 0);
  TEST_ASSERT_EQUAL(-1, h.v().state_age_s);
}

// The logic task can be held up by a flash write: a lapse between two ticks still counts.
void test_lapse_between_ticks() {
  Rig r;
  r.flow(2);
  r.flow(2);
  r.t += 8000;
  r.send(kHealth, "online");
  r.state(1000, 7.5);
  r.tick();
  expect_unknown(r.v(), 1);
  TEST_ASSERT_EQUAL(1, r.v().interval.seq);
}

void test_offline_is_stale_at_once() {
  Rig r;
  r.flow(2);
  r.flow(2);
  r.health = false;
  r.send(kHealth, "offline");
  r.tick();
  expect_unknown(r.v(), 0);
  r.health = true;
  r.run_ms(1000);
  expect_unknown(r.v(), 1);
}

void test_bad_or_retained_is_never_fresh() {
  Rig r;
  r.run_ms(1000);
  r.send(kState, "{\"volume\":\"x\"}");
  r.send(kState, payload(500, 5), true);
  r.tick();
  expect_unknown(r.v(), -1);
  TEST_ASSERT_EQUAL(-1, r.v().state_age_s);
  r.flow(2);
  r.flow(2);
  // An unreadable message takes its volume with it.
  r.run_ms(5000);
  r.send(kState, "{\"volume\":");
  r.tick();
  expect_unknown(r.v(), 1);
  TEST_ASSERT_EQUAL(5, r.v().state_age_s);
  r.flow(2);
  expect_unknown(r.v(), 1);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  // Bad ones alone don't keep it fresh.
  for (int i = 0; i < 10; ++i) {
    r.run_ms(5000);
    r.send(kState, "[]");
  }
  r.tick();
  expect_unknown(r.v(), 0);
}

// --- the broker, the feature, the clock ---------------------------------------------------

void test_reconnect() {
  Rig r;
  r.flow(2);
  r.flow(2);
  r.health = false;
  r.run_ms(2000);  // a short drop: nothing has gone stale
  TEST_ASSERT_EQUAL(1, r.v().fresh);
  const uint32_t old = r.link;
  r.m.link(++r.link);
  r.tick();
  expect_unknown(r.v(), -1);
  TEST_ASSERT_EQUAL(-1, r.v().state_age_s);
  TEST_ASSERT_EQUAL(1, r.v().interval.seq);  // the last interval stays
  // One still queued from the old connection.
  Message m;
  read(kState, payload(600, 7.5).c_str(), &m);
  m.link = old;
  m.t_ms = r.t;
  r.m.message(m, r.now());
  r.tick();
  expect_unknown(r.v(), -1);
  r.health = true;
  r.flow(2, 3000);
  expect_unknown(r.v(), 1);
  r.flow(3);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3, r.v().flow_gpm);
  TEST_ASSERT_EQUAL(2, r.v().interval.seq);  // goes on counting
  // The message can bring the new number before link() does.
  ++r.link;
  r.state(600, 1);
  r.tick();
  TEST_ASSERT_TRUE(std::isnan(r.v().flow_gpm));
}

void test_off_and_back() {
  Rig r;
  r.flow(2);
  r.flow(2);
  r.m.stop(r.now());
  expect_unknown(r.v(), -1);
  TEST_ASSERT_EQUAL(0, r.v().interval.seq);
  r.t += 3000;  // on again, on the same subscription
  r.state(5000, 7.5);
  r.tick();
  TEST_ASSERT_TRUE(std::isnan(r.v().flow_gpm));
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  TEST_ASSERT_EQUAL(2, r.v().interval.seq);
  // Off for longer than the clock's half range.
  r.m.stop(r.now());
  r.t += 3000000000u;
  r.tick();
  expect_unknown(r.v(), -1);
  r.flow(2);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
}

void test_millis_wrap() {
  Rig r(UINT32_MAX - 12000);
  for (int i = 0; i < 6; ++i) {
    r.flow(2);
    TEST_ASSERT_EQUAL(1, r.v().fresh);
    if (i > 0) TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  }
  TEST_ASSERT_EQUAL_FLOAT(5, r.v().interval.dur_s);
  // A silence of a whole turn of the clock is still a silence.
  r.health = false;
  const uint32_t was = r.t;
  for (int i = 0; i < 71; ++i) {  // just short of the turn
    r.t += 60000000;
    r.tick();
    TEST_ASSERT_EQUAL(0, r.v().fresh);
  }
  r.t = was + 500;
  r.tick();
  expect_unknown(r.v(), 0);
  TEST_ASSERT_GREATER_THAN(4000000, r.v().state_age_s);
}

// --- missed, repeated, held up ------------------------------------------------------------

void test_missed_message() {
  Rig r;
  r.flow(2);
  r.flow(2);
  // One lost without a trace reads low, never high, and only for that interval.
  r.run_ms(5000);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1, r.v().flow_gpm);
  TEST_ASSERT_EQUAL_FLOAT(10, r.v().interval.dur_s);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
}

void test_repeated_message() {
  Rig r;
  r.flow(2);
  r.flow(2);
  const auto a = r.v();
  r.run_ms(1000);
  r.state(2 * 3785.4118 * 5 / 60, 2 * 3.7854);
  r.tick();
  const auto b = r.v();
  TEST_ASSERT_EQUAL(a.interval.seq, b.interval.seq);
  TEST_ASSERT_EQUAL_FLOAT(a.flow_gpm, b.flow_gpm);
  TEST_ASSERT_EQUAL(1, b.state_age_s);  // not a new sign of life
  r.run_ms(4000);
  r.state(2 * 3785.4118 * 5 / 60, 2 * 3.7854);  // the same numbers in their own time are new
  r.tick();
  TEST_ASSERT_EQUAL(a.interval.seq + 1, r.v().interval.seq);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
}

// The network holds messages up and delivers three at once.
void test_burst() {
  Rig r;
  r.flow(2);
  r.flow(2);
  TEST_ASSERT_TRUE(r.v().interval.qualifying);
  r.run_ms(15000);
  const double ml = 2 * 3785.4118 * 5 / 60;
  r.state(ml, 7.5);
  r.t += 5;
  r.state(ml + 1, 7.6);
  r.t += 5;
  r.state(ml - 1, 7.4);
  r.tick();
  const auto v = r.v();
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, v.flow_gpm);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 15, v.interval.dur_s);
  TEST_ASSERT_EQUAL_FLOAT(1.5f, v.interval.dp_mean_psi);
  TEST_ASSERT_EQUAL(4, v.interval.seq);
  TEST_ASSERT_FALSE(v.interval.qualifying);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2, r.v().flow_gpm);
  TEST_ASSERT_TRUE(r.v().interval.qualifying);
  // Right after a start there's no interval to join it to.
  Rig s;
  s.run_ms(1000);
  s.state(100, 1);
  s.t += 5;
  s.state(4000, 2);
  s.tick();
  expect_unknown(s.v(), 1);
  s.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 2, s.v().flow_gpm);
}

// --- ΔP and qualifying --------------------------------------------------------------------

void test_dp_mean_covers_its_interval() {
  Rig r;
  r.flow(2);
  r.in.dp_psi = 1;
  r.run_ms(2500);
  r.in.dp_psi = 3;
  r.flow(2, 2500);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 2, r.v().interval.dp_mean_psi);
  r.flow(2);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3, r.v().interval.dp_mean_psi);
  // Not valid throughout: no mean, and not a sample.
  r.in.dp_psi = NAN;
  r.run_ms(500);
  r.in.dp_psi = 3;
  r.flow(2, 4500);
  TEST_ASSERT_TRUE(std::isnan(r.v().interval.dp_mean_psi));
  TEST_ASSERT_FALSE(r.v().interval.qualifying);
  r.flow(2);
  TEST_ASSERT_TRUE(r.v().interval.qualifying);
}

void test_qualifying() {
  auto q = [](double gpm, float p1, float p2, bool brief = false) {
    Rig r;
    r.flow(gpm);
    if (brief) {
      const droplet::Inputs was = r.in;
      r.in.p1_slope = p1;
      r.in.p2_slope = p2;
      r.run_ms(500);
      r.in = was;
      r.flow(gpm, 4500);
    } else {
      r.in.p1_slope = p1;
      r.in.p2_slope = p2;
      r.flow(gpm);
    }
    return r.v().interval.qualifying;
  };
  TEST_ASSERT_TRUE(q(1.1, -0.07f, -0.07f));  // the tank falls 4 psi a minute
  TEST_ASSERT_TRUE(q(5.4, -0.35f, -0.36f));
  TEST_ASSERT_TRUE(q(1.5, 0.3f, 0.3f));  // the pump fills it meanwhile
  TEST_ASSERT_FALSE(q(0.9, 0, 0));
  TEST_ASSERT_FALSE(q(2, -0.6f, -0.6f));
  TEST_ASSERT_FALSE(q(2, -0.07f, -0.25f));  // a second tap opens: ΔP moves
  TEST_ASSERT_FALSE(q(2, -0.07f, -0.25f, true));  // at any time in the interval
  TEST_ASSERT_FALSE(q(2, NAN, -0.07f));
  TEST_ASSERT_FALSE(q(2, -0.07f, NAN));
  Rig r;  // the minimum is a setting
  r.cfg.set(config::Key::QualifyMinGpm, 3);
  r.flow(2);
  r.flow(2);
  TEST_ASSERT_FALSE(r.v().interval.qualifying);
}

// --- in the controller --------------------------------------------------------------------

void test_controller_feature_setting() {
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller c(cfg, nvs, reg);
  uint32_t               t = 1000;
  auto now = [&t] { return clock::Now{t / 1000, 0}; };
  c.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  auto msg = [&](const char* topic, const std::string& p) {
    Message m;
    TEST_ASSERT_TRUE(read(topic, p.c_str(), &m));
    m.link = 1;
    m.t_ms = t;
    c.dropletMessage(m, now());
  };
  auto five = [&](double ml) {
    for (int i = 0; i < 10; ++i) {
      t += 500;
      if (i % 2) msg(kHealth, "online");
      if (i == 9) msg(kState, payload(ml, 1));
      c.dropletLink(1);
      c.featureTick(t, now());
    }
    return c.snapshot(now()).droplet;
  };
  five(600);
  expect_unknown(five(600), -1);  // off: not measured
  c.setFeature(config::Feature::Droplet, config::FeatureMode::Observe, now());
  expect_unknown(five(600), 1);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.9f, five(600).flow_gpm);
  TEST_ASSERT_FALSE(c.snapshot(now()).droplet.interval.qualifying);  // `pressure` is off
  c.setFeature(config::Feature::Droplet, config::FeatureMode::Off, now());
  expect_unknown(c.snapshot(now()).droplet, -1);
  expect_unknown(five(600), -1);
  c.setFeature(config::Feature::Droplet, config::FeatureMode::On, now());
  expect_unknown(c.snapshot(now()).droplet, -1);
  expect_unknown(five(600), 1);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.9f, five(600).flow_gpm);
}

// With pressure, on the io and logic tasks' timing: Waveshare frames at 25 Hz, a 2 Hz tick.
struct House {
  FakeNvs                    nvs;
  config::Config             cfg;
  alerts::AlertRegistry      reg;
  controller::Controller     c{cfg, nvs, reg};
  debounce::Debouncer        di;
  sim::Plant                 plant;
  std::vector<analog::Frame> queue;
  uint32_t                   t = 0, last_state = 0;
  double                     p1 = 50, dp = 2, gpm = 0;
  bool                       droplet = true;

  House() {
    cfg.setFeature(config::Feature::Pressure, config::FeatureMode::On);
    cfg.setFeature(config::Feature::Droplet, config::FeatureMode::On);
    c.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
    c.dropletLink(1);
  }
  clock::Now now() const { return clock::Now{t / 1000, 1800000000 + t / 1000}; }
  void       send(const char* topic, const std::string& p) {
    Message m;
    TEST_ASSERT_TRUE(read(topic, p.c_str(), &m));
    m.link = 1;
    m.t_ms = t;
    c.dropletMessage(m, now());
  }
  void run_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) {
      t += 40;
      p1 -= gpm * 3.8 / 60 / 25;  // the tank
      di.sample(plant.inputs(c.outputs(), now().mono_s));
      analog::Frame f{};
      f.t_ms  = t;
      f.fresh = 0xFF;
      f.mv[0] = static_cast<uint16_t>((0.1 + 0.8 * p1 / 100) * 5000 + i % 3);
      f.mv[1] = static_cast<uint16_t>((0.1 + 0.8 * (p1 - dp) / 100) * 5000 + i % 2);
      f.mv[2] = 5000;
      queue.push_back(f);
      if (droplet && t % 1000 == 0) send(kHealth, "online");
      const uint32_t due = gpm > 0 ? 5000 : 30000;
      if (droplet && t - last_state >= due) {
        send(kState, payload(gpm * 3785.4118 * (t - last_state) / 60000 + (gpm > 0 ? 0 : 12), 0));
        last_state = t;
      }
      if (t % 500 >= 40) continue;
      c.tick(controller::DiFrame{di.levels(), di.valid()}, now());
      for (const analog::Frame& q : queue) c.analogFrame(q);
      queue.clear();
      c.featureTick(t, now());
    }
  }
  controller::Snapshot snap() const { return c.snapshot(now()); }
};

// FR-P7: Droplet at zero allows the 60 s dwell, no Droplet takes 180 s, and a draw stops it.
void test_auto_zero_follows_droplet() {
  House h;
  h.run_s(110);  // the first flow comes at 60 s, with the second message
  TEST_ASSERT_TRUE(h.snap().droplet.flow_gpm == 0);
  TEST_ASSERT_EQUAL(0, h.snap().pressure.zero_events);
  h.run_s(20);
  TEST_ASSERT_EQUAL(1, h.snap().pressure.zero_events);
  House none;
  none.droplet = false;
  none.run_s(170);
  TEST_ASSERT_EQUAL(0, none.snap().pressure.zero_events);
  none.run_s(20);
  TEST_ASSERT_EQUAL(1, none.snap().pressure.zero_events);
  House draw;  // so small that the pressures look stable
  draw.gpm = 0.1;
  draw.run_s(400);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.1f, draw.snap().droplet.flow_gpm);
  TEST_ASSERT_EQUAL(0, draw.snap().pressure.zero_events);
}

// FR-FC2 on real slopes: a steady draw qualifies where FR-P7's `stable` is false, and a second tap doesn't
// until it has left the slope's window.
void test_draw_qualifies() {
  House h;
  h.gpm = 1.5;
  h.run_s(60);
  auto s = h.snap();
  TEST_ASSERT_FALSE(s.pressure.stable);
  TEST_ASSERT_TRUE(s.droplet.interval.qualifying);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 2, s.droplet.interval.dp_mean_psi);
  h.run_s(2);
  h.gpm = 3;
  h.dp  = 4;
  h.run_s(5);
  TEST_ASSERT_FALSE(h.snap().droplet.interval.qualifying);
  h.run_s(20);
  s = h.snap();
  TEST_ASSERT_TRUE(s.droplet.interval.qualifying);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 4, s.droplet.interval.dp_mean_psi);
}

// The largest `interval` and `droplet` objects keep to contract §1.2, and unknown is null.
void test_wire() {
  controller::Snapshot s{};
  s.droplet.fresh        = 1;
  s.droplet.state_age_s  = INT32_MAX;
  s.droplet.health_age_s = INT32_MAX;
  s.droplet.flow_gpm     = -123.456f;
  s.droplet.interval     = {UINT32_MAX, 1800000000, 1234.5f, -123.456f, -12.34f, false};
  char b[comms::kStateMaxBytes];
  const size_t n = comms::build_anomaly(s, b, sizeof b, false);
  TEST_ASSERT_GREATER_THAN(0, n);
  const size_t p = comms::build_pressure(s, b, sizeof b);
  TEST_ASSERT_GREATER_THAN(0, p);
  std::printf("state/anomaly %u bytes, state/pressure %u bytes\n", static_cast<unsigned>(n),
              static_cast<unsigned>(p));
  s.droplet.interval.dp_mean_psi = NAN;
  comms::build_pressure(s, b, sizeof b);
  TEST_ASSERT_NOT_NULL(std::strstr(b, "\"dp_mean_psi\":null,\"qualifying\":false"));
}

void test_show() {
  Rig  r;
  char b[120];
  auto line = [&](size_t i) {
    TEST_ASSERT_TRUE(droplet::show(r.v(), i, b, sizeof b));
    return std::string(b);
  };
  TEST_ASSERT_NOT_NULL(std::strstr(line(0).c_str(), "fresh=unknown"));
  TEST_ASSERT_EQUAL_STRING("flow=unknown", line(1).c_str());
  TEST_ASSERT_EQUAL_STRING("interval: none yet", line(2).c_str());
  r.flow(2);
  r.flow(2);
  TEST_ASSERT_EQUAL_STRING("flow=2.00 gpm", line(1).c_str());
  TEST_ASSERT_EQUAL_STRING(
      "interval seq=1 dur_s=5.0 flow_gpm=2.000 dp_mean_psi=1.50 qualifying=1", line(2).c_str());
  TEST_ASSERT_FALSE(droplet::show(r.v(), 3, b, sizeof b));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_parse);
  RUN_TEST(test_parse_rejects);
  RUN_TEST(test_another_prefix);
  RUN_TEST(test_documented_case);
  RUN_TEST(test_idle_noise_is_zero);
  RUN_TEST(test_nothing_received_is_unknown);
  RUN_TEST(test_health_goes_stale);
  RUN_TEST(test_state_goes_stale);
  RUN_TEST(test_lapse_between_ticks);
  RUN_TEST(test_offline_is_stale_at_once);
  RUN_TEST(test_bad_or_retained_is_never_fresh);
  RUN_TEST(test_reconnect);
  RUN_TEST(test_off_and_back);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_missed_message);
  RUN_TEST(test_repeated_message);
  RUN_TEST(test_burst);
  RUN_TEST(test_dp_mean_covers_its_interval);
  RUN_TEST(test_qualifying);
  RUN_TEST(test_controller_feature_setting);
  RUN_TEST(test_auto_zero_follows_droplet);
  RUN_TEST(test_draw_qualifies);
  RUN_TEST(test_wire);
  RUN_TEST(test_show);
  return UNITY_END();
}

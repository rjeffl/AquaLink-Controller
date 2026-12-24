// SPDX-License-Identifier: MIT
//
// FW-15: mains sense, the mains-loss shutdown and its recovery (FR-PW1 to FR-PW7). The first half drives the
// module alone. The second runs the whole firmware model, through the debouncer, the interlock, flash and
// the warm-reset record, against the simulated Viqua: that's where the relays are checked.

#include <unity.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "board/debounce.h"
#include "config/config.h"
#include "logic/alerts.h"
#include "logic/controller.h"
#include "logic/features.h"
#include "logic/interlock.h"
#include "logic/sim_plant.h"
#include "logic/warm_reset.h"
#include "sensors/power.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using config::ControlMode;
using config::Feature;
using config::FeatureMode;
using config::Key;
using interlock::Phase;
using interlock::Source;
using interlock::SystemCmd;
using interlock::UvCmd;
using interlock::ValveCmd;
using power::RideEnd;
using warm::Kind;

void setUp() {}
void tearDown() {}

namespace {

constexpr int64_t     kT0       = 1800000000;
constexpr ControlMode kModes[]  = {ControlMode::Manual, ControlMode::Auto};
constexpr Kind        kKinds[]  = {Kind::Cold, Kind::Planned, Kind::Crash};
constexpr uint32_t    kMinOffS  = 60;
constexpr uint32_t    kDelayS   = 45;
constexpr uint32_t    kRestoreS = power::kRestoreMs / 1000;

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> data;
  bool fail_write = false, fail_read = false;
  int  writes = 0;  // of "power"
  std::function<void(const uint8_t*)> on_write;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    if (fail_read && std::strcmp(key, power::Monitor::kKey) == 0) {
      *len = kReadError;
      return false;
    }
    auto it = data.find(key);
    *len    = it == data.end() ? 0 : it->second.size();
    if (*len == 0 || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t len) override {
    if (std::strcmp(key, power::Monitor::kKey) == 0) {
      ++writes;
      if (fail_write) return false;
      if (on_write) on_write(d);
    }
    data[key].assign(d, d + len);
    return true;
  }
  bool erase(const char* key) override { return data.erase(key) > 0; }
};

// --- the module alone ---------------------------------------------------------------------

struct Rig {
  FakeNvs&              nvs;
  config::Config        cfg;
  alerts::AlertRegistry reg;
  power::Monitor        m{cfg, nvs, reg};
  uint32_t              t;  // millis()
  uint32_t              s2 = 0;  // half seconds since boot

  explicit Rig(FakeNvs& n, FeatureMode mode = FeatureMode::On, uint32_t t0 = 0) : nvs(n), t(t0) {
    cfg.setFeature(Feature::Mains, mode);
    m.begin(now());
  }
  clock::Now now() const { return clock::Now{s2 / 2, kT0 + s2 / 2, t}; }
  void       tick(int di3) {
    t += 500;
    ++s2;
    m.tick(power::Inputs{t, static_cast<int8_t>(di3)}, now());
  }
  void run(int di3, double seconds) {
    for (int i = 0; i < static_cast<int>(seconds * 2); ++i) tick(di3);
  }
  power::View v() const { return m.view(); }
  bool        active(AlertId id) const {
    alerts::AlertRecord r[alerts::kAlertCount];
    const size_t        n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return r[i].active;
    }
    return false;
  }
  std::string reason(AlertId id) const {
    alerts::AlertRecord r[alerts::kAlertCount];
    const size_t        n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return r[i].reason;
    }
    return "";
  }
};

}  // namespace

void test_normal_transfer_is_timed_and_quiet() {
  FakeNvs nvs;
  Rig     r(nvs);
  TEST_ASSERT_EQUAL(-1, r.v().mains);
  r.run(1, 5);
  TEST_ASSERT_EQUAL(1, r.v().mains);
  TEST_ASSERT_EQUAL(-1, r.v().mains_absent_s);
  TEST_ASSERT_EQUAL(0, r.v().mains_loss_shutdown);
  TEST_ASSERT_EQUAL(0, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(-1, r.v().last_ride_through_s);
  r.run(0, 20);
  TEST_ASSERT_EQUAL(0, r.v().mains);
  TEST_ASSERT_INT32_WITHIN(1, 20, r.v().mains_absent_s);
  r.tick(1);
  TEST_ASSERT_EQUAL(1, r.v().mains);  // DI 3 as it reads
  TEST_ASSERT_EQUAL(-1, r.v().mains_absent_s);
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_EQUAL(20, r.v().last_ride_through_s);
  TEST_ASSERT_TRUE(r.v().last_ride_through_end == RideEnd::Restored);
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
  TEST_ASSERT_FALSE(r.m.shutdown());
  // Kept in flash.
  r.run(1, 2);
  Rig again(nvs);
  again.tick(1);
  TEST_ASSERT_EQUAL(20, again.v().last_ride_through_s);
  TEST_ASSERT_EQUAL(1, again.v().ride_throughs);
  TEST_ASSERT_FALSE(again.m.shutdown());
}

void test_the_two_delays_are_separate() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.cfg.set(Key::MainsAlertS, 30);
  r.cfg.set(Key::MainsLossDelayS, 90);
  r.run(1, 5);
  r.run(0, 30);
  TEST_ASSERT_FALSE(r.active(AlertId::GeneratorFail));
  r.run(0, 1);
  TEST_ASSERT_TRUE(r.active(AlertId::GeneratorFail));
  r.run(0, 59);
  TEST_ASSERT_FALSE(r.m.shutdown());
  r.run(0, 1);
  TEST_ASSERT_TRUE(r.m.shutdown());
  TEST_ASSERT_TRUE(r.active(AlertId::MainsLossShutdown));
  TEST_ASSERT_EQUAL(1, r.v().mains_loss_shutdown);
  TEST_ASSERT_EQUAL(90, r.v().last_ride_through_s);
  TEST_ASSERT_TRUE(r.v().last_ride_through_end == RideEnd::Shutdown);
  // One outage, one ride-through, however long it goes on.
  r.run(0, 600);
  r.run(1, kRestoreS - 1);
  TEST_ASSERT_TRUE(r.m.shutdown());
  r.run(1, 2);
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_FALSE(r.active(AlertId::MainsLossShutdown));
  TEST_ASSERT_FALSE(r.active(AlertId::GeneratorFail));
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(90, r.v().last_ride_through_s);
}

void test_unknown_is_neither_absent_nor_restored() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(-1, 600);
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_EQUAL(-1, r.v().mains);
  TEST_ASSERT_EQUAL(-1, r.v().mains_absent_s);
  r.run(1, 5);
  r.run(0, 40);
  r.run(-1, 600);
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_FALSE(r.active(AlertId::GeneratorFail));
  r.run(0, 4);
  TEST_ASSERT_FALSE(r.m.shutdown());
  r.run(0, 3);
  TEST_ASSERT_TRUE(r.m.shutdown());
  // In force through anything but an unbroken return.
  r.run(-1, 600);
  TEST_ASSERT_TRUE(r.m.shutdown());
  for (int i = 0; i < 50; ++i) {
    r.run(1, kRestoreS - 1);
    r.run(-1, 1);
  }
  TEST_ASSERT_TRUE(r.m.shutdown());
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_FALSE(r.m.shutdown());
  // An outage with an unknown spell in it, or whose start wasn't seen, isn't a figure for the trend.
  TEST_ASSERT_EQUAL(0, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(-1, r.v().last_ride_through_s);
  Rig b(nvs);
  b.run(0, 20);
  b.run(1, 20);
  TEST_ASSERT_EQUAL(0, b.v().ride_throughs);
}

// A span that ends at an unknown reading still counts.
void test_absent_time_beside_an_unknown_reading_counts() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  int s = 0;
  while (!r.m.shutdown() && s < 400) {
    r.tick(0);
    r.tick(-1);
    ++s;
  }
  TEST_ASSERT_INT_WITHIN(2, 2 * kDelayS, s);
}

void test_flapping_counts_the_time_absent() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  // 2 s out, 1 s back: 45 s of absence after 67 s.
  int s = 0;
  while (!r.m.shutdown() && s < 200) {
    r.run(s % 3 == 2 ? 1 : 0, 1);
    ++s;
  }
  TEST_ASSERT_INT_WITHIN(3, 67, s);
  // Never fires at a tick that reads present, whatever the total.
  FakeNvs np, nq;
  Rig     p(np);
  p.run(1, 5);
  p.run(0, 45);
  p.run(1, 9);
  TEST_ASSERT_FALSE(p.m.shutdown());
  // A return of kRestoreMs is a new outage.
  Rig q(nq);
  for (int i = 0; i < 20; ++i) {
    q.run(1, kRestoreS + 1);
    q.run(0, 44);
    TEST_ASSERT_FALSE(q.m.shutdown());
  }
}

void test_millis_wrap() {
  // The wrap falls in the outage, at the shutdown and in the return.
  for (uint32_t before : {1000u, 20000u, 49500u, 50000u, 50500u, 55000u, 61000u, 66000u}) {
    FakeNvs nvs;
    Rig     r(nvs, FeatureMode::On, 0u - before);
    r.m.board(power::Board{25, 12}, r.t);
    r.run(1, 5);
    r.run(0, 45);
    TEST_ASSERT_FALSE(r.m.shutdown());
    r.tick(0);
    TEST_ASSERT_TRUE(r.m.shutdown());
    TEST_ASSERT_EQUAL(45, r.v().last_ride_through_s);
    r.run(1, kRestoreS);
    TEST_ASSERT_TRUE(r.m.shutdown());
    r.tick(1);
    TEST_ASSERT_FALSE(r.m.shutdown());
    TEST_ASSERT_TRUE(std::isnan(r.v().vin_v));  // stale by now
  }
}

void test_observe_and_off_decide_nothing() {
  FakeNvs nvs;
  Rig     r(nvs, FeatureMode::Observe);
  features::apply(r.cfg, r.reg, r.now());
  r.run(1, 5);
  r.run(0, 300);
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_EQUAL(0, r.v().mains_loss_shutdown);
  TEST_ASSERT_EQUAL(300, r.v().mains_absent_s + 1);
  TEST_ASSERT_TRUE(r.active(AlertId::GeneratorFail));
  TEST_ASSERT_TRUE(r.active(AlertId::MainsLossShutdown));  // log-only: what it would have done
  TEST_ASSERT_EQUAL(0, r.reg.notifySeq());
  TEST_ASSERT_TRUE(r.reg.rollup() == alerts::Rollup::Ok);
  // To `on` past the delay: at the next tick, and it notifies although the notice was acknowledged.
  r.reg.ackAllInfo(alerts::AckSource::Remote, r.now());
  r.cfg.setFeature(Feature::Mains, FeatureMode::On);
  features::apply(r.cfg, r.reg, r.now());
  const uint32_t seq = r.reg.notifySeq();
  r.tick(0);
  TEST_ASSERT_TRUE(r.m.shutdown());
  TEST_ASSERT_GREATER_THAN(seq, r.reg.notifySeq());
  // Back to `observe`: over at once, and still timed.
  r.cfg.setFeature(Feature::Mains, FeatureMode::Observe);
  r.tick(0);
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_GREATER_OR_EQUAL(300, r.v().mains_absent_s);
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);  // ended by the shutdown, once
  TEST_ASSERT_TRUE(r.v().last_ride_through_end == RideEnd::Shutdown);
  // Without one, the ride-through at `observe` lasts until the return.
  r.run(0, 100);
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_EQUAL(100, r.v().last_ride_through_s);
  TEST_ASSERT_TRUE(r.v().last_ride_through_end == RideEnd::Restored);
}

// The log-only notice doesn't outlast `observe`, whatever keeps the shutdown from firing at `on`.
void test_the_observe_notice_ends_at_on() {
  for (int why = 0; why < 3; ++why) {
    FakeNvs nvs;
    Rig     r(nvs, FeatureMode::Observe);
    r.run(1, 5);
    r.run(0, 60);
    TEST_ASSERT_TRUE(r.active(AlertId::MainsLossShutdown));
    if (why == 2) r.cfg.set(Key::MainsLossDelayS, 300);
    r.cfg.setFeature(Feature::Mains, FeatureMode::On);
    r.tick(why == 0 ? 1 : why == 1 ? -1 : 0);
    TEST_ASSERT_FALSE(r.m.shutdown());
    TEST_ASSERT_FALSE(r.active(AlertId::MainsLossShutdown));
    r.run(0, 300);
    TEST_ASSERT_TRUE(r.m.shutdown());
    TEST_ASSERT_EQUAL_STRING("Mains is out: valve closed, UV off", r.reason(AlertId::MainsLossShutdown).c_str());
    r.cfg.setFeature(Feature::Mains, FeatureMode::Observe);
    r.tick(why - 1);  // whatever DI 3 reads
    TEST_ASSERT_EQUAL_STRING("Mains is out past the delay. Set to observe: nothing closed",
                             r.reason(AlertId::MainsLossShutdown).c_str());
  }
}

void test_each_outage_alerts() {
  FakeNvs nvs;
  Rig     r(nvs);
  for (int i = 0; i < 3; ++i) {
    r.run(1, kRestoreS + 1);
    TEST_ASSERT_FALSE(r.active(AlertId::GeneratorFail));
    r.run(0, 60);
    TEST_ASSERT_TRUE(r.active(AlertId::GeneratorFail));
    TEST_ASSERT_TRUE(r.active(AlertId::MainsLossShutdown));
  }
}

// The shutdown's state goes to flash at the next tick that may write, however recent the last write.
void test_the_shutdown_is_saved_at_once() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  r.run(0, 2);
  r.run(1, kRestoreS + 1);  // a ride-through, just written
  TEST_ASSERT_EQUAL(1, nvs.writes);
  r.run(0, 45);
  r.tick(0);
  TEST_ASSERT_TRUE(r.m.shutdown());
  TEST_ASSERT_EQUAL(1, nvs.writes);
  for (int i = 0; i < 5; ++i) {
    r.t += 500;
    ++r.s2;
    r.m.tick(power::Inputs{r.t, 0, false}, r.now());
  }
  TEST_ASSERT_EQUAL(1, nvs.writes);
  r.tick(0);
  TEST_ASSERT_EQUAL(2, nvs.writes);
  TEST_ASSERT_EQUAL(1, nvs.data["power"][5] & 1);
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_EQUAL(3, nvs.writes);
  TEST_ASSERT_EQUAL(0, nvs.data["power"][5] & 1);
}

// A shutdown in flash that isn't in force is cleared there, so that a later boot can't resume it.
void test_a_stale_shutdown_is_cleared_in_flash() {
  FakeNvs src;
  {
    Rig r(src);
    r.run(1, 5);
    r.run(0, 60);
  }
  const auto stored = src.data["power"];
  TEST_ASSERT_EQUAL(1, stored[5] & 1);
  FakeNvs a;
  a.data["power"] = stored;
  Rig r(a, FeatureMode::Observe);
  r.run(1, 1);
  TEST_ASSERT_EQUAL(0, a.data["power"][5] & 1);
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);
  // Unreadable at the boot, then read with nothing else to save.
  FakeNvs b;
  b.data["power"] = stored;
  b.fail_read     = true;
  Rig q(b);
  q.run(1, 2);
  TEST_ASSERT_EQUAL(-1, q.v().ride_throughs);
  b.fail_read = false;
  q.run(1, 61);
  TEST_ASSERT_FALSE(q.m.shutdown());
  TEST_ASSERT_EQUAL(1, q.v().ride_throughs);
  TEST_ASSERT_EQUAL(0, b.data["power"][5] & 1);
}

void test_stop_resolves_and_forgets_the_outage() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  r.run(0, 60);
  TEST_ASSERT_TRUE(r.m.shutdown());
  r.m.stop(r.now());
  TEST_ASSERT_FALSE(r.m.shutdown());
  TEST_ASSERT_FALSE(r.active(AlertId::GeneratorFail));
  TEST_ASSERT_FALSE(r.active(AlertId::MainsLossShutdown));
  TEST_ASSERT_EQUAL(-1, r.v().mains);
  TEST_ASSERT_EQUAL(-1, r.v().ride_throughs);
  Rig again(nvs);  // and flash has the end of it
  TEST_ASSERT_FALSE(again.m.shutdown());
  r.run(0, 45);
  TEST_ASSERT_FALSE(r.m.shutdown());  // the whole delay again
  r.run(0, 1);
  TEST_ASSERT_TRUE(r.m.shutdown());
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);  // the first only: this one's start wasn't seen
  // `off` with DI 3 last present, and mains already out at the change back.
  r.run(1, kRestoreS + 1);
  r.m.stop(r.now());
  r.run(0, 20);
  r.run(1, kRestoreS + 1);
  TEST_ASSERT_EQUAL(1, r.v().ride_throughs);
}

void test_failed_flash() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  nvs.fail_write = true;
  r.run(0, 46);
  TEST_ASSERT_TRUE(r.m.shutdown());  // the decision doesn't wait for flash
  r.run(0, 7);
  TEST_ASSERT_EQUAL(2, nvs.writes);  // again after 5 s
  TEST_ASSERT_FALSE(r.m.flush(r.now()));
  r.run(0, 600);
  TEST_ASSERT_LESS_OR_EQUAL(17, nvs.writes);  // then up to a minute apart
  TEST_ASSERT_TRUE(r.m.shutdown());
  nvs.fail_write = false;
  r.run(0, 61);
  TEST_ASSERT_TRUE(r.m.flush(r.now()));
  Rig again(nvs);
  TEST_ASSERT_TRUE(again.m.shutdown());
  again.tick(0);
  TEST_ASSERT_EQUAL(1, again.v().ride_throughs);
}

void test_unreadable_and_corrupt_records() {
  FakeNvs nvs;
  {
    Rig r(nvs);
    for (int i = 0; i < 3; ++i) {
      r.run(1, 70);
      r.run(0, 10 + i);
    }
    r.run(1, 70);
  }
  const auto good = nvs.data["power"];
  nvs.fail_read   = true;
  Rig r(nvs);
  r.run(1, 5);
  r.run(0, 30);
  r.run(1, 70);
  TEST_ASSERT_EQUAL(-1, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(30, r.v().last_ride_through_s);  // this one was seen
  TEST_ASSERT_TRUE(good == nvs.data["power"]);        // never written over
  nvs.fail_read = false;
  r.run(1, 61);
  TEST_ASSERT_EQUAL(4, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(30, r.v().last_ride_through_s);
  for (size_t i = 0; i < good.size(); ++i) {
    nvs.data["power"] = good;
    nvs.data["power"][i] ^= 0x41;
    Rig c(nvs);
    TEST_ASSERT_FALSE(c.m.shutdown());
    c.tick(1);
    TEST_ASSERT_EQUAL(0, c.v().ride_throughs);
  }
  for (size_t n : {0u, 1u, 17u, 19u, 64u}) {
    nvs.data["power"] = std::vector<uint8_t>(n, 0xFF);
    Rig c(nvs);
    c.tick(1);
    TEST_ASSERT_FALSE(c.m.shutdown());
    TEST_ASSERT_EQUAL(0, c.v().ride_throughs);
  }
}

void test_writes_are_few_while_mains_flaps() {
  FakeNvs nvs;
  Rig     r(nvs);
  for (int i = 0; i < 300; ++i) {  // an hour
    r.run(1, 11);
    r.run(0, 1);
  }
  TEST_ASSERT_LESS_OR_EQUAL(62, nvs.writes);
  TEST_ASSERT_EQUAL(299, r.v().ride_throughs);
  const int n = nvs.writes;
  r.run(1, 3600);
  TEST_ASSERT_LESS_OR_EQUAL(n + 1, nvs.writes);  // and none with nothing to say
}

void test_data_reset() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.run(1, 5);
  r.run(0, 20);
  r.run(1, 20);
  r.run(0, 60);
  TEST_ASSERT_EQUAL(2, r.v().ride_throughs);
  TEST_ASSERT_TRUE(r.m.forget(r.now()));
  TEST_ASSERT_EQUAL(0, r.v().ride_throughs);
  TEST_ASSERT_EQUAL(-1, r.v().last_ride_through_s);
  TEST_ASSERT_TRUE(r.m.shutdown());  // it isn't history
  Rig again(nvs);
  TEST_ASSERT_TRUE(again.m.shutdown());
  r.run(1, 20);
  TEST_ASSERT_EQUAL(0, r.v().ride_throughs);
  // In an outage before its shutdown: that one began before the reset.
  r.run(0, 20);
  TEST_ASSERT_TRUE(r.m.forget(r.now()));
  r.run(1, 20);
  TEST_ASSERT_EQUAL(0, r.v().ride_throughs);
  // Not between the decision and the relays, nor while the caller says it may not.
  r.run(0, 45);
  r.tick(0);
  TEST_ASSERT_TRUE(r.m.shutdown());
  int n = nvs.writes;
  TEST_ASSERT_TRUE(r.m.forget(r.now()));
  TEST_ASSERT_EQUAL(n, nvs.writes);
  r.tick(0);
  TEST_ASSERT_EQUAL(++n, nvs.writes);
  TEST_ASSERT_TRUE(r.m.forget(r.now(), false));
  TEST_ASSERT_EQUAL(n, nvs.writes);
  r.tick(0);
  TEST_ASSERT_EQUAL(++n, nvs.writes);
  nvs.fail_write = true;
  TEST_ASSERT_FALSE(r.m.forget(r.now()));
  // An unreadable record goes too.
  FakeNvs bad;
  bad.data["power"] = nvs.data["power"];
  bad.fail_read     = true;
  Rig u(bad);
  u.tick(1);
  TEST_ASSERT_EQUAL(-1, u.v().ride_throughs);
  TEST_ASSERT_TRUE(u.m.forget(u.now()));
  TEST_ASSERT_EQUAL(0, u.v().ride_throughs);
}

void test_board_sensors() {
  FakeNvs nvs;
  Rig     r(nvs);
  r.tick(1);
  TEST_ASSERT_TRUE(std::isnan(r.v().enclosure_f));
  TEST_ASSERT_TRUE(std::isnan(r.v().vin_v));
  r.m.board(power::Board{30, 12.084f}, r.t);
  r.tick(1);
  TEST_ASSERT_EQUAL_FLOAT(86, r.v().enclosure_f);
  TEST_ASSERT_EQUAL_FLOAT(12.084f, r.v().vin_v);
  r.m.board(power::Board{0, 0}, r.t);  // freezing is a temperature, 0 V is a failed read
  r.tick(1);
  TEST_ASSERT_EQUAL_FLOAT(32, r.v().enclosure_f);
  TEST_ASSERT_TRUE(std::isnan(r.v().vin_v));
  for (const power::Board& b : {power::Board{NAN, NAN}, power::Board{127.9f, 40}, power::Board{-60, -1}}) {
    r.m.board(b, r.t);
    r.tick(1);
    TEST_ASSERT_TRUE(std::isnan(r.v().enclosure_f));
    TEST_ASSERT_TRUE(std::isnan(r.v().vin_v));
  }
  r.m.board(power::Board{30, 12}, r.t);
  r.run(1, 34);
  TEST_ASSERT_FALSE(std::isnan(r.v().vin_v));
  r.run(1, 2);
  TEST_ASSERT_TRUE(std::isnan(r.v().vin_v));
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());  // reported only
  char line[96];
  for (size_t i = 0; i < 3; ++i) TEST_ASSERT_TRUE(power::show(r.v(), i, line, sizeof line));
  TEST_ASSERT_FALSE(power::show(r.v(), 3, line, sizeof line));
}

// --- the whole firmware ---------------------------------------------------------------------

namespace {

struct Firmware {
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl;
  debounce::Debouncer    di;
  interlock::HoldGuard   guard;
  explicit Firmware(FakeNvs& n) : ctl(cfg, n, reg) {}
};

struct Device {
  FakeNvs     nvs;
  sim::Plant  plant;
  uint8_t     mem[warm::kMemLen];
  bool        ac = false, k1 = false;  // the relays
  ControlMode mode;
  FeatureMode mains;
  uint32_t    delay_s;
  uint32_t    base = 0;  // millis() at boot
  uint64_t    ms = 0, wall_ms = 0;
  bool        di3_unknown = false;
  std::unique_ptr<Firmware> fw;
  std::function<void()> before_features;
  int         strikes = 0, opens = 0;     // UV and valve switched on
  uint64_t    uv_off_ms = 0;              // the last time UV went off
  uint64_t    shortest_off_ms = UINT64_MAX;

  explicit Device(ControlMode m, FeatureMode f = FeatureMode::On, uint32_t delay = kDelayS,
                  uint32_t base_ms = 0)
      : mode(m), mains(f), delay_s(delay), base(base_ms) {
    plant.warm_s = 20;
    // FR-V10, FR-UV9 and RISK-17: no flash write of this module's comes between a decision to shut down
    // and the relays.
    nvs.on_write = [this](const uint8_t* d) {
      if ((d[5] & 1) != 0) TEST_ASSERT_FALSE_MESSAGE(ac || k1, "flash before the relays");
    };
    boot(Kind::Cold);
  }
  controller::Controller& ctl() { return fw->ctl; }
  clock::Now now() const {
    return clock::Now{static_cast<uint32_t>(ms / 1000), kT0 + static_cast<int64_t>(wall_ms / 1000),
                      base + static_cast<uint32_t>(ms)};
  }
  void drive(bool uv, bool valve) {
    if (uv && !ac) {
      ++strikes;
      if (uv_off_ms != 0 && wall_ms - uv_off_ms < shortest_off_ms) shortest_off_ms = wall_ms - uv_off_ms;
    }
    if (!uv && ac) uv_off_ms = wall_ms;
    if (valve && !k1) {
      ++opens;
      TEST_ASSERT_TRUE_MESSAGE(uv, "the valve opened without UV");
      TEST_ASSERT_FALSE_MESSAGE(ctl().interlock().anyLatch(), "the valve opened past a latch");
    }
    ac = uv;
    k1 = valve;
  }
  void boot(Kind kind) {
    if (kind == Kind::Cold) {
      if (ac) uv_off_ms = wall_ms;
      ac = k1 = false;
      std::memset(mem, 0xA5, sizeof mem);
    }
    warm::Record     r;
    const bool       have = warm::load(mem, &r);
    const warm::Boot b    = warm::decide(have ? &r : nullptr, kind, warm::Latches{true, ac, k1, 0});
    if (ac && !b.start.hold_uv) uv_off_ms = wall_ms;
    ac = ac && b.start.hold_uv;
    k1 = k1 && b.start.hold_valve;
    warm::save(mem, b.record);
    ms = 0;
    fw = std::make_unique<Firmware>(nvs);
    fw->cfg.setControlMode(mode);
    fw->cfg.setFeature(Feature::Mains, mains);
    fw->cfg.set(Key::MainsLossDelayS, delay_s);
    fw->cfg.set(Key::UvMinOnS, 90);
    fw->cfg.set(Key::UvMinOffS, kMinOffS);
    fw->ctl.begin(kind == Kind::Cold      ? controller::BootReason::PowerOn
                  : kind == Kind::Planned ? controller::BootReason::Software
                                          : controller::BootReason::Panic,
                  storage::LoadReport{}, now(), b);
    out();
  }
  void out() {
    const auto o = fw->guard.limit(ctl().outputs(), static_cast<uint32_t>(ms));
    drive(o.uv_power, o.valve_relay);
  }
  void step() {
    ms += 40;
    wall_ms += 40;
    fw->di.sample(plant.inputs(interlock::Outputs{ac, k1}, static_cast<uint32_t>(wall_ms / 1000)));
    if (ms % 500 < 40) {
      const uint8_t valid = fw->di.valid() & static_cast<uint8_t>(di3_unknown ? ~controller::kDiMains : 0xFF);
      ctl().tick(controller::DiFrame{fw->di.levels(), valid}, now());
      if (ctl().warmRecordDue()) warm::save(mem, ctl().warmRecord(now()));
      out();  // as app/tasks.cpp: the relays first
      if (before_features) before_features();
      ctl().featureTick(base + static_cast<uint32_t>(ms), now());
    }
    out();
  }
  void run_ms(uint32_t t) {
    for (uint32_t i = 0; i < t / 40; ++i) step();
  }
  void run_s(uint32_t s) { run_ms(s * 1000); }
  bool until(const std::function<bool()>& f, uint32_t max_s) {
    for (uint32_t i = 0; i < max_s * 25; ++i) {
      if (f()) return true;
      step();
    }
    return f();
  }
  controller::Snapshot snap() { return ctl().snapshot(now()); }
  Phase phase() { return snap().system.phase; }
  void  control(ControlMode m) {
    mode = m;
    ctl().setControlMode(m);
  }
  void  set(FeatureMode m) {
    mains = m;
    ctl().setFeature(Feature::Mains, m, now());
  }
  void open() {
    run_s(2);
    ctl().systemCommand(SystemCmd::On, now());
    TEST_ASSERT_TRUE(until([this] { return phase() == Phase::On; }, 400));
    run_s(100);
    counts();
  }
  void counts() {
    strikes = opens = 0;
    shortest_off_ms = UINT64_MAX;
  }
  // Mains out until the shutdown.
  void lose() {
    plant.mains = false;
    TEST_ASSERT_TRUE(until([this] { return !ac && !k1; }, delay_s + 3));
  }
  void expect_on(const char* why = "") {
    TEST_ASSERT_TRUE_MESSAGE(ac, why);
    TEST_ASSERT_TRUE_MESSAGE(k1, why);
  }
  // The interlock counts whole seconds.
  void expect_min_off() { TEST_ASSERT_TRUE(shortest_off_ms >= (kMinOffS - 1) * 1000); }
  void expect_off(const char* why = "") {
    TEST_ASSERT_FALSE_MESSAGE(ac, why);
    TEST_ASSERT_FALSE_MESSAGE(k1, why);
  }
};

}  // namespace

void test_transfer_moves_nothing() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    for (uint32_t s : {1u, 15u, 30u, 43u}) {
      d.plant.mains = false;
      for (uint32_t i = 0; i < s * 25; ++i) {
        d.step();
        d.expect_on();
      }
      d.plant.mains = true;
      d.run_s(60);
      d.expect_on();
      TEST_ASSERT_INT32_WITHIN(1, s, d.snap().power.last_ride_through_s);
    }
    TEST_ASSERT_EQUAL(0, d.strikes);
    TEST_ASSERT_EQUAL(4, d.snap().power.ride_throughs);
    TEST_ASSERT_EQUAL(0, d.fw->reg.listedCount());
  }
}

void test_shutdown_and_recovery() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.plant.mains = false;
    d.run_s(kDelayS - 1);
    d.expect_on();
    d.run_s(3);
    d.expect_off();
    auto s = d.snap();
    TEST_ASSERT_TRUE(s.system.phase == Phase::MainsLoss);
    TEST_ASSERT_TRUE(s.uv.off_reason == interlock::UvOffReason::MainsLoss);
    TEST_ASSERT_EQUAL(1, s.power.mains_loss_shutdown);
    TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::MainsLossShutdown));
    TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::GeneratorFail));
    TEST_ASSERT_TRUE(s.system.test.result == interlock::TestResult::None);  // no test for a mains loss
    d.run_s(1000);
    d.expect_off();
    d.plant.mains = true;
    d.run_s(kRestoreS + 2);
    TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
    d.run_s(600);
    if (m == ControlMode::Auto) {
      d.expect_on("auto comes back");
      TEST_ASSERT_EQUAL(1, d.strikes);
      TEST_ASSERT_EQUAL(1, d.opens);
    } else {
      d.expect_off("manual waits for a command");
      TEST_ASSERT_FALSE(d.snap().system.on);
      TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now()).result !=
                       interlock::Result::Rejected);
      d.run_s(200);
      d.expect_on("and takes one");
    }
    TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());
  }
}

// FR-PW5: a latch keeps the valve closed after the return, until the panel clears it. UV may run.
void test_recovery_with_a_latch() {
  for (ControlMode m : kModes) {
    for (bool before : {false, true}) {
      Device d(m);
      d.open();
      if (before) {
        d.plant.lamp_ok = false;
        d.run_s(5);
        TEST_ASSERT_TRUE(d.ctl().interlock().latched(AlertId::UvFault));
        d.plant.mains = false;
        d.run_s(kDelayS + 3);
        d.expect_off();
        d.plant.lamp_ok = true;
      } else {
        d.lose();
        d.plant.nc_open = true;  // DI 2 reads ready with UV off
        d.run_s(20);
        TEST_ASSERT_TRUE(d.ctl().interlock().latched(AlertId::UvSenseFault));
        d.plant.nc_open = false;
      }
      const uint8_t latches = d.ctl().interlock().latchMask();
      d.opens = 0;
      d.plant.mains = true;
      d.run_s(900);
      TEST_ASSERT_EQUAL_HEX8(latches, d.ctl().interlock().latchMask());
      TEST_ASSERT_EQUAL(0, d.opens);
      TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac);
      TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
      d.ctl().panelClear(d.now());
      d.run_s(300);
      TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.k1);
    }
  }
}

// What the user turned off stays off, whether it was before the outage, in it, or after the shutdown.
void test_recovery_never_turns_on_what_was_off() {
  for (ControlMode m : kModes) {
    for (int when = 0; when < 3; ++when) {
      for (int what = 0; what < 4; ++what) {
        for (bool lock : {false, true}) {
          Device d(m);
          d.open();
          if (when == 1) {
            d.plant.mains = false;
            d.run_s(20);
          }
          if (when == 2) d.lose();
          switch (what) {
            case 0: d.ctl().systemCommand(SystemCmd::Off, d.now()); break;
            case 1: d.ctl().uvCommand(UvCmd::Off, d.now()); break;
            case 2: d.ctl().valveCommand(ValveCmd::Closed, d.now()); break;
            case 3: d.ctl().panelShutdown(d.now()); break;
          }
          if (lock) d.ctl().panelLock(true);
          if (when == 0) d.run_s(20);
          d.opens = d.strikes = 0;
          d.plant.mains = false;
          d.run_s(kDelayS + 60);
          d.expect_off();
          d.plant.mains = true;
          d.run_s(600);
          TEST_ASSERT_EQUAL(0, d.opens);
          TEST_ASSERT_FALSE(d.k1);
          // Only the valve was closed: UV was still wanted, and in `auto` it comes back.
          TEST_ASSERT_EQUAL(what == 2 && m == ControlMode::Auto, d.ac);
        }
      }
    }
  }
}

// FR-A10: the lock stops commands, not the automatic recovery.
void test_recovery_with_the_panel_locked() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.ctl().panelLock(true);
    d.lose();
    d.plant.mains = true;
    d.run_s(600);
    TEST_ASSERT_TRUE(d.snap().system.locked);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
    TEST_ASSERT_EQUAL_STRING("panel_locked",
                             d.ctl().systemCommand(SystemCmd::On, d.now()).reason);
  }
}

void test_di3_unknown_moves_nothing() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.di3_unknown = true;
    d.plant.mains = false;
    d.run_s(600);
    d.expect_on();
    TEST_ASSERT_EQUAL(-1, d.snap().power.mains);
    d.di3_unknown = false;
    d.lose();
    d.di3_unknown = true;
    d.plant.mains = true;
    d.run_s(600);
    d.expect_off("unknown isn't restored");
    TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
    d.di3_unknown = false;
    d.run_s(300);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
  }
}

void test_mains_leaves_and_joins_on() {
  for (ControlMode m : kModes) {
    for (FeatureMode away : {FeatureMode::Off, FeatureMode::Observe}) {
      // In force: it ends at once, and the interlock recovers with mains still out.
      Device d(m);
      d.open();
      d.lose();
      d.set(away);
      d.run_s(1);
      TEST_ASSERT_TRUE(d.phase() != Phase::MainsLoss);
      TEST_ASSERT_EQUAL(away == FeatureMode::Off, !d.fw->reg.listed(AlertId::MainsLossShutdown));
      d.run_s(300);
      TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
      d.expect_min_off();
      if (m == ControlMode::Manual) {
        d.ctl().systemCommand(SystemCmd::On, d.now());
        d.run_s(200);
      }
      d.expect_on();
      // On again with mains still out. From `observe` the time so far counts.
      d.set(FeatureMode::On);
      d.run_s(2);
      if (away == FeatureMode::Off) {
        d.expect_on("the whole delay");
        d.run_s(kDelayS);
      }
      d.expect_off();
      // Off and back on once mains has returned: nothing left over fires it.
      d.set(FeatureMode::Off);
      d.plant.mains = true;
      d.run_s(300);
      if (m == ControlMode::Manual) {
        d.ctl().systemCommand(SystemCmd::On, d.now());
        d.run_s(200);
      }
      d.expect_on();
      d.set(FeatureMode::On);
      d.strikes = 0;
      for (int i = 0; i < 25 * 60; ++i) {
        d.step();
        d.expect_on("a stale decision");
      }
    }
  }
}

// Off and on between two ticks, in a shutdown and out of it.
void test_a_quick_off_and_on() {
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  d.plant.mains = true;
  d.run_s(5);
  d.set(FeatureMode::Off);
  d.set(FeatureMode::On);
  TEST_ASSERT_TRUE(d.until([&] { return d.ac && d.k1; }, 300));
  d.run_s(60);
  d.expect_on();
  TEST_ASSERT_EQUAL(1, d.strikes);
}

void test_reset_with_mains_out() {
  for (ControlMode m : kModes) {
    for (Kind k : kKinds) {
      Device d(m);
      d.open();
      d.plant.mains = false;
      d.run_s(30);
      d.boot(k);
      TEST_ASSERT_EQUAL(k != Kind::Cold, d.ac);  // FR-A8 holds UV
      d.run_s(kDelayS - 1);
      TEST_ASSERT_EQUAL(k != Kind::Cold, d.ac);
      TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
      d.run_s(4);
      d.expect_off();
      TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
      TEST_ASSERT_EQUAL(0, d.snap().power.ride_throughs);  // part of one isn't a figure
      d.counts();
      d.plant.mains = true;
      d.run_s(300);
      TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
    }
  }
}

// With a delay longer than the minimum off-time, `auto` would power UV again before the delay had
// passed a second time.
void test_reset_with_a_shutdown_in_force() {
  for (ControlMode m : kModes) {
    for (Kind k : kKinds) {
      Device d(m, FeatureMode::On, 300);
      d.open();
      d.lose();
      d.run_s(2);
      d.counts();
      for (int i = 0; i < 3; ++i) {
        d.boot(k);
        TEST_ASSERT_TRUE(d.ctl().interlock().persistedModes().uv ==
                         (m == ControlMode::Auto && !(k == Kind::Crash && i == 2)
                              ? interlock::UvMode::Auto
                              : interlock::UvMode::Off));
        d.run_s(200);
        TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
        TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::MainsLossShutdown));
      }
      d.run_s(600);
      TEST_ASSERT_EQUAL(0, d.strikes);
      TEST_ASSERT_EQUAL(1, d.snap().power.ride_throughs);
      d.plant.mains = true;
      d.run_s(400);
      // The third crash in 10 minutes keeps everything off (FR-A8), and the end of an outage doesn't undo that.
      const bool back = m == ControlMode::Auto && k != Kind::Crash;
      TEST_ASSERT_EQUAL(back, d.ac && d.k1);
      TEST_ASSERT_EQUAL(back ? 1 : 0, d.strikes);
    }
  }
}

// The UPS ran out in the shutdown, and mains is back at the boot.
void test_boot_after_the_ups_ran_out() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.lose();
    d.run_s(2);
    d.plant.mains = true;
    d.boot(Kind::Cold);
    d.counts();
    d.run_s(kMinOffS - 2);
    TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
    d.run_s(200);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
  }
}

// Flash missed the end of a shutdown. A reset that holds UV must not cut it for that.
void test_stale_shutdown_in_flash() {
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  d.run_s(2);
  d.nvs.fail_write = true;
  d.plant.mains    = true;
  d.run_s(300);
  d.expect_on();
  for (Kind k : {Kind::Planned, Kind::Crash}) {
    d.counts();
    d.boot(k);
    d.run_s(200);
    d.expect_on();
    TEST_ASSERT_EQUAL(0, d.strikes);
  }
  // With `mains` no longer at `on`, a power cut brings nothing back from it either.
  d.set(FeatureMode::Observe);
  d.plant.mains = false;
  d.boot(Kind::Cold);
  d.run_s(1);
  TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
  d.run_s(300);
  d.expect_on();
}

// Mains comes back at every instant around the shutdown.
void test_return_as_the_shutdown_fires() {
  for (ControlMode m : kModes) {
    int fired = 0, held = 0;
    for (uint32_t at = (kDelayS - 1) * 1000; at < (kDelayS + 3) * 1000; at += 120) {
      Device d(m);
      d.open();
      d.plant.mains = false;
      d.run_ms(at);
      d.plant.mains = true;
      d.run_s(3);
      const bool shut = !d.ac;
      TEST_ASSERT_EQUAL(!shut, d.k1);
      (shut ? fired : held)++;
      d.run_s(400);
      if (shut) {
        TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
        TEST_ASSERT_EQUAL(m == ControlMode::Auto ? 1 : 0, d.strikes);
        if (m == ControlMode::Auto) d.expect_min_off();
      } else {
        d.expect_on();
        TEST_ASSERT_EQUAL(0, d.strikes);
      }
      TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());
    }
    TEST_ASSERT_GREATER_THAN(5, fired);
    TEST_ASSERT_GREATER_THAN(5, held);
  }
}

void test_flapping_never_cycles_the_lamp_early() {
  // After a shutdown, returns shorter than kRestoreMs strike nothing.
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  for (int i = 0; i < 100; ++i) {
    d.plant.mains = true;
    d.run_s(kRestoreS - 1);
    d.plant.mains = false;
    d.run_s(3);
  }
  TEST_ASSERT_EQUAL(0, d.strikes);
  // Pseudorandom outages: each strike is a minimum off-time after the last off.
  uint32_t seed = 1;
  auto     pick = [&](uint32_t n) { return (seed = seed * 1103515245u + 12345u) / 65536u % n; };
  Device   e(ControlMode::Auto);
  e.open();
  int shutdowns = 0;
  for (int i = 0; i < 400; ++i) {
    e.plant.mains = i % 2 != 0;
    const bool was = e.ac;
    e.run_s(1 + pick(pick(3) == 0 ? 120 : 30));
    shutdowns += was && !e.ac;
  }
  TEST_ASSERT_GREATER_THAN(5, shutdowns);
  TEST_ASSERT_GREATER_THAN(5, e.strikes);
  e.expect_min_off();
  e.plant.mains = true;
  e.run_s(300);
  e.expect_on("and it always ends");
}

void test_shutdown_in_a_test_a_warm_up_and_a_planned_off() {
  for (ControlMode m : kModes) {
    // The interlock test, with a contact that hasn't opened. Mains is already out for long enough at `on`.
    for (uint32_t ms = 1500; ms <= 9000; ms += 480) {
      Device d(m);
      d.open();
      d.plant.contact_stuck = true;
      d.plant.mains = false;
      d.run_ms((kDelayS + 1) * 1000 - ms);
      d.expect_on();
      d.ctl().systemCommand(SystemCmd::Off, d.now());
      TEST_ASSERT_TRUE(d.until([&] { return !d.k1; }, 1 + ms / 1000 + 2));
      const auto t = d.snap().system.test.result;
      TEST_ASSERT_TRUE(t == interlock::TestResult::Inconclusive);
      TEST_ASSERT_FALSE(d.ctl().interlock().anyLatch());
      d.plant.contact_stuck = false;
      d.plant.mains = true;
      d.run_s(400);
      d.expect_off("it was turned off");
    }
    // Warm-up.
    Device w(m);
    w.plant.warm_s = 200;
    w.run_s(2);
    w.ctl().systemCommand(SystemCmd::On, w.now());
    TEST_ASSERT_TRUE(w.until([&] { return w.ac; }, 100));
    w.run_s(10);
    w.lose();
    w.plant.mains = true;
    w.counts();
    w.run_s(20);
    w.expect_off();
    w.run_s(400);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, w.ac && w.k1);
    TEST_ASSERT_FALSE(w.ctl().interlock().anyLatch());  // a whole warm-up window again
    // A planned off that waits for the minimum on-time.
    Device p(m);
    p.run_s(2);
    p.ctl().systemCommand(SystemCmd::On, p.now());
    TEST_ASSERT_TRUE(p.until([&] { return p.ac && p.k1; }, 200));
    p.fw->cfg.set(Key::UvMinOnS, 3600);
    p.ctl().systemCommand(SystemCmd::Off, p.now());
    p.run_s(5);
    TEST_ASSERT_TRUE(p.phase() == Phase::OffWait);
    p.lose();
    p.plant.mains = true;
    p.run_s(400);
    p.expect_off();
  }
}

void test_flash_failure_never_holds_up_the_valve() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.nvs.fail_write = d.nvs.fail_read = true;
    d.lose();
    d.run_s(200);
    d.expect_off();
    d.plant.mains = true;
    d.run_s(400);
    TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
    d.boot(Kind::Cold);  // and a record that can't be read says nothing about a shutdown
    d.run_s(2);
    TEST_ASSERT_EQUAL(0, d.snap().power.mains_loss_shutdown);
    TEST_ASSERT_EQUAL(-1, d.snap().power.ride_throughs);
  }
}

void test_wrap_in_the_whole_firmware() {
  for (uint32_t before : {200000u, 330000u, 345000u, 400000u}) {
    Device d(ControlMode::Auto, FeatureMode::On, kDelayS, 0u - before);
    d.open();
    d.plant.mains = false;
    d.run_s(kDelayS - 1);
    d.expect_on();
    d.run_s(3);
    d.expect_off();
    d.plant.mains = true;
    d.run_s(300);
    d.expect_on();
    TEST_ASSERT_EQUAL(1, d.strikes);
  }
}

// FR-C8. One unit has `mains` at `off` or `observe` and the other never loses mains. Through every kind of
// outage, a lamp fault, commands and resets, their relays, latches and modes agree at every pass.
void test_off_and_observe_never_move_a_relay() {
  for (ControlMode m : kModes) {
    for (FeatureMode f : {FeatureMode::Off, FeatureMode::Observe}) {
      Device a(m, f), b(m, f);
      bool   opened = false, latched = false, noted = false;
      for (uint32_t i = 0; i < 25 * 3600; ++i) {
        const uint32_t s = i / 25;
        a.plant.mains    = !(s % 400 > 200 || (s > 2000 && s < 2100 && s % 3 != 0));
        a.di3_unknown    = s > 2500 && s < 2560;
        for (Device* d : {&a, &b}) {
          d->plant.lamp_ok = s < 1200 || s > 1210;
          if (i == 25 * 5 || i == 25 * 1400 || i == 25 * 2300) d->ctl().systemCommand(SystemCmd::On, d->now());
          if (i == 25 * 1300) d->ctl().panelClear(d->now());
          if (i == 25 * 1900) d->ctl().systemCommand(SystemCmd::Off, d->now());
          if (i == 25 * 2700) d->boot(Kind::Planned);
          if (i == 25 * 2900) d->boot(Kind::Crash);
          if (i == 25 * 3100) d->boot(Kind::Cold);
          d->step();
        }
        TEST_ASSERT_EQUAL(b.ac, a.ac);
        TEST_ASSERT_EQUAL(b.k1, a.k1);
        TEST_ASSERT_EQUAL_HEX8(b.ctl().interlock().latchMask(), a.ctl().interlock().latchMask());
        TEST_ASSERT_TRUE(a.phase() == b.phase());
        opened  = opened || a.k1;
        latched = latched || a.ctl().interlock().anyLatch();
        noted   = noted || a.fw->reg.listed(AlertId::MainsLossShutdown);
      }
      TEST_ASSERT_TRUE(opened && latched);
      TEST_ASSERT_EQUAL(f == FeatureMode::Observe, noted);
      TEST_ASSERT_EQUAL(f == FeatureMode::Off, a.snap().power.mains < 0);
      TEST_ASSERT_EQUAL(f == FeatureMode::Off ? 0u : 1u, a.nvs.data.count("power"));
    }
  }
}

// FR-UV9: turning the feature off in an interlock test writes nothing before the relay opens.
void test_feature_off_in_a_test_writes_nothing() {
  Device d(ControlMode::Auto);
  d.open();
  for (int i = 0; i < 2; ++i) {  // the second is still waiting to be saved
    d.plant.mains = false;
    d.run_s(3);
    d.plant.mains = true;
    d.run_s(kRestoreS + 2);
  }
  d.plant.contact_stuck = true;
  d.ctl().systemCommand(SystemCmd::Off, d.now());
  d.run_s(1);
  TEST_ASSERT_TRUE(d.phase() == Phase::Testing);
  const int n = d.nvs.writes;
  d.set(FeatureMode::Off);
  TEST_ASSERT_EQUAL(n, d.nvs.writes);
  d.run_s(20);
  TEST_ASSERT_TRUE(d.ctl().flush(d.now()));
  TEST_ASSERT_EQUAL(n + 1, d.nvs.writes);
}

// Nor does an outage that ends in one.
void test_nothing_is_written_in_an_interlock_test() {
  Device d(ControlMode::Auto);
  d.open();
  d.plant.mains = false;
  d.run_s(3);
  d.plant.mains = true;
  d.run_s(kRestoreS - 2);
  d.plant.contact_stuck = true;
  d.ctl().systemCommand(SystemCmd::Off, d.now());
  d.run_s(1);
  const int n = d.nvs.writes;
  int ended = 0;
  while (d.phase() == Phase::Testing) {
    TEST_ASSERT_EQUAL(n, d.nvs.writes);
    ended += d.snap().power.ride_throughs == 1;
    d.step();
  }
  TEST_ASSERT_GREATER_THAN(25, ended);  // it had something to save for over a second
  d.run_s(2);
  TEST_ASSERT_EQUAL(n + 1, d.nvs.writes);
}

// FR-C9 between the tick that decides and the one that moves the relays: nvs.on_write checks the order.
void test_data_reset_as_the_shutdown_fires() {
  for (ControlMode m : kModes) {
    Device d(m);
    d.open();
    d.plant.mains = false;
    TEST_ASSERT_TRUE(d.until([&] { return d.snap().power.mains_loss_shutdown == 1; }, kDelayS + 3));
    d.expect_on();
    TEST_ASSERT_TRUE(d.ctl().benchDataReset(d.now()));
    d.run_s(1);
    d.expect_off();
    TEST_ASSERT_EQUAL(1, d.nvs.data["power"][5] & 1);
  }
}

// The user's change to `on` with the log-only notice listed. The first cases don't shut down, so nothing about
// a shutdown may be sent or stay listed. The last does, and says so.
void test_the_observe_notice_is_never_sent() {
  for (int why = 0; why < 4; ++why) {
    Device d(ControlMode::Auto, FeatureMode::Observe);
    d.open();
    d.fw->cfg.set(Key::MainsAlertS, 300);  // so that the only alert is the shutdown's
    d.plant.mains = false;
    d.run_s(60);
    TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::MainsLossShutdown));
    const uint32_t seq = d.fw->reg.notifySeq();
    if (why == 0) d.plant.mains = true;
    if (why == 1) d.di3_unknown = true;
    if (why == 2) d.fw->cfg.set(Key::MainsLossDelayS, 300);
    d.run_s(3);
    d.set(FeatureMode::On);
    TEST_ASSERT_EQUAL(seq, d.fw->reg.notifySeq());
    TEST_ASSERT_FALSE(d.fw->reg.listed(AlertId::MainsLossShutdown));
    d.run_s(5);
    TEST_ASSERT_EQUAL(why == 3 ? seq + 1 : seq, d.fw->reg.notifySeq());
    TEST_ASSERT_EQUAL(why == 3, d.fw->reg.listed(AlertId::MainsLossShutdown));
    TEST_ASSERT_EQUAL(why != 3, d.ac && d.k1);
  }
}

// FR-C9 in an interlock test waits for the end of it. With `mains` at `off` nothing would, so it's at once.
void test_data_reset_in_an_interlock_test() {
  Device d(ControlMode::Auto);
  d.open();
  d.plant.mains = false;
  d.run_s(3);
  d.plant.mains = true;
  d.run_s(kRestoreS + 5);
  d.plant.contact_stuck = true;
  d.ctl().systemCommand(SystemCmd::Off, d.now());
  d.run_s(1);
  TEST_ASSERT_TRUE(d.phase() == Phase::Testing);
  const int n = d.nvs.writes;
  TEST_ASSERT_TRUE(d.ctl().benchDataReset(d.now()));
  TEST_ASSERT_EQUAL(n, d.nvs.writes);
  d.run_s(20);
  TEST_ASSERT_EQUAL(n + 1, d.nvs.writes);
  d.set(FeatureMode::Off);
  TEST_ASSERT_TRUE(d.ctl().benchDataReset(d.now()));
  TEST_ASSERT_EQUAL(n + 2, d.nvs.writes);
}

namespace {

// Away, with P1 falling slowly: what an away test (FR-D5) needs besides the system off. Again after a boot.
void away_and_leaking(Device& d) {
  d.ctl().setFeature(Feature::Pressure, FeatureMode::Observe, d.now());
  d.ctl().setAway(true);
  d.before_features = [&d] {
    const double  p1 = 50 - 0.05 / 60 * static_cast<double>(d.wall_ms) / 1000;
    analog::Frame f{};
    f.t_ms  = d.base + static_cast<uint32_t>(d.ms);
    f.fresh = 0xFF;
    f.mv[0] = f.mv[1] = static_cast<uint16_t>((0.1 + 0.8 * p1 / 100) * 5000 + d.ms / 500 % 3);
    f.mv[2] = 5000;
    d.ctl().analogFrame(f);
  };
}

}  // namespace

// FR-D5: a shutdown isn't the user turning the system off, so it starts no away test: not in it, not after a
// reset in it, and not after mains returns.
void test_a_shutdown_starts_no_away_test() {
  for (ControlMode m : kModes) {
    for (int reset = 0; reset < 4; ++reset) {
      Device d(m);
      away_and_leaking(d);
      d.open();
      d.lose();
      if (reset > 0) {
        d.run_s(2);
        d.boot(kKinds[reset - 1]);
        away_and_leaking(d);
      }
      d.run_s(3600);
      d.expect_off();
      TEST_ASSERT_FALSE(d.snap().leaks.away.have);
      if (reset > 0) continue;  // off since a boot counts as off, once the shutdown is over
      d.plant.mains = true;
      d.run_s(3600);
      TEST_ASSERT_EQUAL(m == ControlMode::Auto, d.ac && d.k1);
      TEST_ASSERT_FALSE(d.snap().leaks.away.have);
    }
  }
}

// One that the user's own off started goes on through an outage.
void test_an_away_test_goes_on_through_an_outage() {
  for (ControlMode m : kModes) {
    Device d(m);
    away_and_leaking(d);
    d.open();
    d.ctl().systemCommand(SystemCmd::Off, d.now());
    d.run_s(1500);
    d.plant.mains = false;
    d.run_s(600);
    TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
    d.plant.mains = true;
    d.run_s(1500);
    d.expect_off();
    TEST_ASSERT_TRUE(d.snap().leaks.away.have);
    TEST_ASSERT_GREATER_THAN(2700, d.snap().leaks.away.dur_s);
  }
}

// `observe` and back to `on` between two ticks, in a shutdown: its alert stays.
void test_a_quick_observe_and_on_keeps_the_alert() {
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  d.run_s(2);
  d.set(FeatureMode::Observe);
  d.set(FeatureMode::On);
  d.run_s(30);
  d.expect_off();
  TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
  TEST_ASSERT_TRUE(d.fw->reg.listed(AlertId::MainsLossShutdown));
}

// The control mode changes while a shutdown holds.
void test_control_mode_changes_in_a_shutdown() {
  Device d(ControlMode::Manual);
  d.open();
  d.lose();
  d.ctl().setControlMode(ControlMode::Auto);
  d.plant.mains = true;
  d.run_s(400);
  d.expect_off("the shutdown ended manual's commands");
}

namespace {

// Nothing moves until a command, and then UV and the valve both take one.
void expect_waits_for_a_command(Device& d) {
  d.counts();
  d.run_s(900);
  TEST_ASSERT_EQUAL(0, d.strikes);
  TEST_ASSERT_EQUAL(0, d.opens);
  d.expect_off("it waits for a command");
  TEST_ASSERT_FALSE(d.snap().system.on);
  TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::Off);
  TEST_ASSERT_TRUE(d.snap().valve.mode == interlock::ValveMode::Closed || d.mode == ControlMode::Auto);
  TEST_ASSERT_TRUE(d.ctl().uvCommand(UvCmd::On, d.now()).result == interlock::Result::Accepted);
  d.run_s(100);
  TEST_ASSERT_TRUE_MESSAGE(d.ac, "UV can be turned back on");
  TEST_ASSERT_TRUE(d.ctl().valveCommand(ValveCmd::OpenRequest, d.now()).result ==
                   interlock::Result::Accepted);
  d.run_s(5);
  d.expect_on("and the valve opened");
}

}  // namespace

// FR-PW5, contract §4.0: `auto` to `manual` in a shutdown leaves UV `off`, so that both wait for a command.
void test_auto_to_manual_in_a_shutdown() {
  for (int then = 0; then < 5; ++then) {
    Device d(ControlMode::Auto);
    d.open();
    d.lose();
    d.run_s(20);
    d.control(ControlMode::Manual);
    d.run_s(1);
    TEST_ASSERT_TRUE(d.phase() == Phase::MainsLoss);
    TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::Off);
    TEST_ASSERT_TRUE(d.snap().uv.off_reason == interlock::UvOffReason::MainsLoss);
    TEST_ASSERT_TRUE(d.ctl().interlock().persistedModes().uv == interlock::UvMode::Off);
    // Back to `auto` before mains returns: the modes stay (contract §4.0), so it waits too.
    if (then == 1) d.control(ControlMode::Auto);
    if (then >= 2) d.boot(kKinds[then - 2]);
    d.run_s(5);
    d.expect_off();
    d.plant.mains = true;
    expect_waits_for_a_command(d);
  }
}

// The same from a UV mode of `on`: turned on in `manual`, and `auto` left it (contract §4.0).
void test_auto_to_manual_with_uv_mode_on() {
  for (int reset = 0; reset < 4; ++reset) {
    Device d(ControlMode::Manual);
    d.open();
    d.control(ControlMode::Auto);
    d.run_s(5);
    TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::On);
    d.lose();
    d.run_s(5);
    if (reset > 0) d.boot(kKinds[reset - 1]);
    d.run_s(5);
    d.control(ControlMode::Manual);
    d.run_s(1);
    TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::Off);
    d.plant.mains = true;
    expect_waits_for_a_command(d);
  }
}

// The change at every tick around the shutdown and around the end of it, with the valve still closing or
// UV inside its minimum on-time. Only a change after the end finds UV wanted, and that's as before.
void test_auto_to_manual_at_any_instant() {
  for (bool min_on : {false, true}) {
    for (uint32_t at = 0; at < 4000; at += 120) {
      Device d(ControlMode::Auto);
      d.open();
      if (min_on) d.fw->cfg.set(Key::UvMinOnS, 3600);
      d.plant.mains = false;
      d.run_ms((kDelayS - 1) * 1000 + at);
      d.control(ControlMode::Manual);
      d.run_s(5);
      d.expect_off();
      d.plant.mains = true;
      expect_waits_for_a_command(d);
    }
  }
  int waits = 0, comes_back = 0;
  for (uint32_t at = 0; at < 4000; at += 120) {
    Device d(ControlMode::Auto);
    d.open();
    d.lose();
    d.run_s(5);
    d.plant.mains = true;
    d.run_ms((kRestoreS - 1) * 1000 + at);
    const bool in_force = d.phase() == Phase::MainsLoss;
    d.control(ControlMode::Manual);
    if (in_force) {
      expect_waits_for_a_command(d);
    } else {
      d.run_s(400);
      TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::On);
      TEST_ASSERT_TRUE(d.ac);
      TEST_ASSERT_FALSE(d.k1);
    }
    (in_force ? waits : comes_back)++;
  }
  TEST_ASSERT_GREATER_THAN(5, waits);
  TEST_ASSERT_GREATER_THAN(5, comes_back);
}

void test_auto_to_manual_in_a_shutdown_with_a_latch() {
  for (int then = 0; then < 4; ++then) {
    Device d(ControlMode::Auto);
    d.open();
    d.lose();
    d.plant.nc_open = true;  // DI 2 reads ready with UV off
    d.run_s(20);
    d.plant.nc_open = false;
    TEST_ASSERT_TRUE(d.ctl().interlock().latched(AlertId::UvSenseFault));
    d.control(ControlMode::Manual);
    d.run_s(1);
    if (then > 0) d.boot(kKinds[then - 1]);
    d.plant.mains = true;
    d.counts();
    d.run_s(600);
    TEST_ASSERT_TRUE(d.ctl().interlock().latched(AlertId::UvSenseFault));
    TEST_ASSERT_TRUE(d.ctl().systemCommand(SystemCmd::On, d.now()).result == interlock::Result::Rejected);
    d.ctl().panelClear(d.now());
    expect_waits_for_a_command(d);
  }
}

// What was off or closed stays so, and an `off` in the shutdown isn't lost by the change.
void test_auto_to_manual_keeps_what_was_off() {
  for (bool valve : {false, true}) {
    Device d(ControlMode::Auto);
    d.open();
    d.lose();
    if (valve) {
      d.ctl().valveCommand(ValveCmd::Closed, d.now());
    } else {
      d.ctl().uvCommand(UvCmd::Off, d.now());
    }
    d.control(ControlMode::Manual);
    d.run_s(5);
    d.plant.mains = true;
    expect_waits_for_a_command(d);
  }
  // A command after the change and before mains returns still counts: UV only.
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  d.control(ControlMode::Manual);
  d.run_s(1);
  const auto r = d.ctl().uvCommand(UvCmd::On, d.now());
  TEST_ASSERT_TRUE(r.result == interlock::Result::Deferred);
  TEST_ASSERT_EQUAL_STRING("mains_loss", r.reason);
  d.run_s(100);
  d.expect_off();
  d.plant.mains = true;
  d.run_s(400);
  TEST_ASSERT_TRUE(d.ac);
  TEST_ASSERT_FALSE(d.k1);
}

// Outside a shutdown the change moves nothing: with mains present, in an outage before the delay, and at
// `observe` past it.
void test_auto_to_manual_outside_a_shutdown() {
  for (int when = 0; when < 3; ++when) {
    Device d(ControlMode::Auto, when == 2 ? FeatureMode::Observe : FeatureMode::On);
    d.open();
    d.plant.mains = when == 0;
    d.run_s(when == 2 ? 100 : 20);
    d.control(ControlMode::Manual);
    d.run_s(10);
    d.expect_on();
    TEST_ASSERT_TRUE(d.snap().uv.mode == interlock::UvMode::On);
    TEST_ASSERT_TRUE(d.snap().valve.mode == interlock::ValveMode::OpenRequest);
    d.plant.mains = true;
    d.run_s(100);
    d.expect_on();
  }
}

// FR-C9, and a planned restart in the outage.
void test_data_reset_and_restart_in_a_shutdown() {
  Device d(ControlMode::Auto);
  d.open();
  d.lose();
  d.plant.nc_open = true;
  d.run_s(20);
  d.plant.nc_open = false;
  const uint8_t latches = d.ctl().interlock().latchMask();
  TEST_ASSERT_NOT_EQUAL(0, latches);
  TEST_ASSERT_TRUE(d.ctl().benchDataReset(d.now()));
  d.run_s(5);
  d.expect_off();
  TEST_ASSERT_EQUAL_HEX8(latches, d.ctl().interlock().latchMask());
  TEST_ASSERT_EQUAL(0, d.ctl().requestRestart(d.now()));
  TEST_ASSERT_TRUE(d.ctl().flush(d.now()));
  d.boot(Kind::Planned);
  d.run_s(30);
  TEST_ASSERT_EQUAL(1, d.snap().power.mains_loss_shutdown);
  TEST_ASSERT_EQUAL_HEX8(latches, d.ctl().interlock().latchMask());
  TEST_ASSERT_EQUAL(0, d.snap().power.ride_throughs);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_normal_transfer_is_timed_and_quiet);
  RUN_TEST(test_the_two_delays_are_separate);
  RUN_TEST(test_unknown_is_neither_absent_nor_restored);
  RUN_TEST(test_absent_time_beside_an_unknown_reading_counts);
  RUN_TEST(test_flapping_counts_the_time_absent);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_observe_and_off_decide_nothing);
  RUN_TEST(test_the_observe_notice_ends_at_on);
  RUN_TEST(test_each_outage_alerts);
  RUN_TEST(test_the_shutdown_is_saved_at_once);
  RUN_TEST(test_a_stale_shutdown_is_cleared_in_flash);
  RUN_TEST(test_stop_resolves_and_forgets_the_outage);
  RUN_TEST(test_failed_flash);
  RUN_TEST(test_unreadable_and_corrupt_records);
  RUN_TEST(test_writes_are_few_while_mains_flaps);
  RUN_TEST(test_data_reset);
  RUN_TEST(test_board_sensors);
  RUN_TEST(test_transfer_moves_nothing);
  RUN_TEST(test_shutdown_and_recovery);
  RUN_TEST(test_recovery_with_a_latch);
  RUN_TEST(test_recovery_never_turns_on_what_was_off);
  RUN_TEST(test_recovery_with_the_panel_locked);
  RUN_TEST(test_di3_unknown_moves_nothing);
  RUN_TEST(test_mains_leaves_and_joins_on);
  RUN_TEST(test_a_quick_off_and_on);
  RUN_TEST(test_reset_with_mains_out);
  RUN_TEST(test_reset_with_a_shutdown_in_force);
  RUN_TEST(test_boot_after_the_ups_ran_out);
  RUN_TEST(test_stale_shutdown_in_flash);
  RUN_TEST(test_return_as_the_shutdown_fires);
  RUN_TEST(test_flapping_never_cycles_the_lamp_early);
  RUN_TEST(test_shutdown_in_a_test_a_warm_up_and_a_planned_off);
  RUN_TEST(test_flash_failure_never_holds_up_the_valve);
  RUN_TEST(test_wrap_in_the_whole_firmware);
  RUN_TEST(test_off_and_observe_never_move_a_relay);
  RUN_TEST(test_feature_off_in_a_test_writes_nothing);
  RUN_TEST(test_nothing_is_written_in_an_interlock_test);
  RUN_TEST(test_data_reset_as_the_shutdown_fires);
  RUN_TEST(test_a_shutdown_starts_no_away_test);
  RUN_TEST(test_an_away_test_goes_on_through_an_outage);
  RUN_TEST(test_a_quick_observe_and_on_keeps_the_alert);
  RUN_TEST(test_the_observe_notice_is_never_sent);
  RUN_TEST(test_data_reset_in_an_interlock_test);
  RUN_TEST(test_control_mode_changes_in_a_shutdown);
  RUN_TEST(test_auto_to_manual_in_a_shutdown);
  RUN_TEST(test_auto_to_manual_with_uv_mode_on);
  RUN_TEST(test_auto_to_manual_at_any_instant);
  RUN_TEST(test_auto_to_manual_in_a_shutdown_with_a_latch);
  RUN_TEST(test_auto_to_manual_keeps_what_was_off);
  RUN_TEST(test_auto_to_manual_outside_a_shutdown);
  RUN_TEST(test_data_reset_and_restart_in_a_shutdown);
  return UNITY_END();
}

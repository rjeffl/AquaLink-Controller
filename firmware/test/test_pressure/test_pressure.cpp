// SPDX-License-Identifier: MIT
//
// FW-09: synthetic 25 Hz traces through the front end and the pressure pipeline: conversion,
// calibration, every fault, statistics, auto-zero, low pressure and the publish gate.

#include <unity.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "config/config.h"
#include "logic/alerts.h"
#include "logic/features.h"
#include "sensors/analog.h"
#include "sensors/pressure.h"
#include "storage/nvs_store.h"

using namespace aqualink;
using alerts::AlertId;
using alerts::Severity;
using config::ChannelCal;
using config::Key;
using pressure::Fault;
using pressure::Inputs;
using pressure::Low;
using pressure::Pipeline;
using pressure::Pump;
using pressure::View;

namespace {

class FakeNvs : public storage::Backend {
 public:
  std::map<std::string, std::vector<uint8_t>> m;
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    auto it = m.find(key);
    *len    = it == m.end() ? 0 : it->second.size();
    if (it == m.end() || *len > cap) return false;
    std::memcpy(buf, it->second.data(), *len);
    return true;
  }
  bool write(const char* key, const uint8_t* d, size_t n) override {
    m[key].assign(d, d + n);
    return true;
  }
  bool erase(const char* key) override { return m.erase(key) > 0; }
};

constexpr uint32_t kPassMs = 40;

struct Rig {
  FakeNvs               own;
  FakeNvs&              nvs;
  config::Config        cfg;
  alerts::AlertRegistry reg;
  analog::FrontEnd      fe{cfg, reg};
  Pipeline              p{cfg, nvs, reg, fe};

  uint32_t t;
  uint32_t passes = 0;
  // The plant.
  double p1 = 50, p2 = 50, rail = 5000;
  int    raw1 = -1, raw2 = -1;  // mV, over the transducer
  bool   bus = true, frozen = false;
  Inputs in{Pump::Off, false, 0};
  uint16_t last[8] = {};

  explicit Rig(FakeNvs* shared = nullptr, uint32_t t0 = 1000, const config::Config* c = nullptr)
      : nvs(shared ? *shared : own), t(t0) {
    if (c != nullptr) cfg = *c;
    p.begin(now());
  }
  clock::Now now() const { return clock::Now{t / 1000, 0}; }
  double     noise(int ch) const { return static_cast<int>((passes * 7 + ch * 3) % 5) - 2; }
  uint16_t   mv(double psi, int ch) const {
    return static_cast<uint16_t>(std::lround((0.1 + 0.8 * psi / 100) * rail + noise(ch)));
  }
  void pass() {
    t += kPassMs;
    ++passes;
    if (bus) {
      analog::Frame f{};
      f.t_ms  = t;
      f.mv[0] = raw1 >= 0 ? static_cast<uint16_t>(raw1) : mv(p1, 0);
      f.mv[1] = raw2 >= 0 ? static_cast<uint16_t>(raw2) : mv(p2, 1);
      f.mv[2] = static_cast<uint16_t>(rail);
      if (frozen) std::memcpy(f.mv, last, sizeof last);
      for (int i = 0; i < 8; ++i) f.fresh |= static_cast<uint8_t>((f.mv[i] != last[i]) << i);
      std::memcpy(last, f.mv, sizeof last);
      fe.sample(f);
      p.sample(f);
    }
    if (passes % 12 == 0) tick();
  }
  void tick() {
    fe.tick(t, now());
    p.tick(in, now());
  }
  void run(double s) {
    for (int n = static_cast<int>(std::lround(s * 1000 / kPassMs)); n > 0; --n) pass();
  }
  // Ramps P1 and P2 together.
  void ramp(double to, double s) {
    const int    n  = static_cast<int>(std::lround(s * 1000 / kPassMs));
    const double d1 = (to - p1) / n;
    for (int i = 0; i < n; ++i) {
      p1 += d1;
      p2 += d1;
      pass();
    }
  }
  bool active(AlertId id) const {
    alerts::AlertRecord r[alerts::kAlertCount];
    const size_t        n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return r[i].active;
    }
    return false;
  }
  alerts::AlertRecord rec(AlertId id) const {
    alerts::AlertRecord r[alerts::kAlertCount];
    const size_t        n = reg.snapshot(r, alerts::kAlertCount);
    for (size_t i = 0; i < n; ++i) {
      if (r[i].id == id) return r[i];
    }
    return alerts::AlertRecord{};
  }
  View v() const { return p.view(); }
  void cal(size_t ch, std::initializer_list<config::CalPoint> pts) {
    ChannelCal c{};
    for (const config::CalPoint& q : pts) c.pts[c.n++] = q;
    TEST_ASSERT_TRUE(cfg.setCalibration(ch, c));
  }
  void droplet(float gpm) {
    in.droplet_fresh = true;
    in.flow_gpm      = gpm;
  }
};

}  // namespace

void setUp() {}
void tearDown() {}

// --- conversion and calibration ---------------------------------------------------------

void test_convert() {
  ChannelCal c{};
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, pressure::convert(c, 0.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 50.0f, pressure::convert(c, 2.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, pressure::convert(c, 4.5f));
  c.n      = 1;  // an offset, nominal span
  c.pts[0] = {0.54f, 0.0f};
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, pressure::convert(c, 0.54f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 50.0f, pressure::convert(c, 2.54f));
  c.n      = 2;  // offset and span, carried on at both ends
  c.pts[0] = {1.0f, 10.0f};
  c.pts[1] = {3.0f, 70.0f};
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 40.0f, pressure::convert(c, 2.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -5.0f, pressure::convert(c, 0.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, pressure::convert(c, 4.0f));
  c.n      = 3;  // each segment its own line
  c.pts[2] = {4.0f, 80.0f};
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 40.0f, pressure::convert(c, 2.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 70.0f, pressure::convert(c, 3.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, pressure::convert(c, 3.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 85.0f, pressure::convert(c, 4.5f));
}

// FR-P2: the rail cancels, so neither the reading nor a calibration point depends on it.
void test_ratiometric() {
  for (double rail : {4600.0, 5000.0, 5170.0, 5400.0}) {
    Rig r;
    r.rail = rail;
    r.run(2);
    TEST_ASSERT_TRUE(r.v().p[0].valid);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 50.0f, r.v().p[0].mean);
    TEST_ASSERT_FLOAT_WITHIN(0.005f, 2.5f, r.v().p[0].norm_v);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, static_cast<float>(rail / 1000), r.v().rail_v);
  }
}

void test_uncalibrated_is_marked() {
  Rig r;
  r.cal(0, {{0.5f, 2.0f}, {4.5f, 102.0f}});
  r.run(2);
  TEST_ASSERT_TRUE(r.v().p[0].calibrated);
  TEST_ASSERT_FALSE(r.v().p[1].calibrated);
  TEST_ASSERT_TRUE(r.v().p[1].valid);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 52.0f, r.v().p[0].mean);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 50.0f, r.v().p[1].mean);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 2.0f, r.v().dp_mean);
}

// A new calibration applies at once, with no jump left in the statistics.
void test_calibration_change_while_running() {
  Rig r;
  r.run(15);
  r.cal(0, {{0.5f, 10.0f}});
  r.tick();
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 60.0f, r.v().p[0].psi);
  r.run(1);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 60.0f, r.v().p[0].min);
}

// --- validity (FR-P4) --------------------------------------------------------------------

void test_nothing_before_the_first_read() {
  Rig r;
  r.bus = false;
  r.run(0.9);
  TEST_ASSERT_FALSE(r.v().p[0].valid);
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::None);
  TEST_ASSERT_FALSE(r.v().rail_valid);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
  r.run(1);  // never answered
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::Modbus);
  TEST_ASSERT_TRUE(r.active(AlertId::ModbusComm));
}

void test_stale_modbus() {
  Rig r;
  r.run(5);
  r.bus = false;
  r.run(0.9);
  TEST_ASSERT_TRUE(r.v().p[0].valid);  // held
  r.run(1);
  for (const pressure::Channel& c : r.v().p) {
    TEST_ASSERT_FALSE(c.valid);
    TEST_ASSERT_TRUE(c.fault == Fault::Modbus);
  }
  TEST_ASSERT_FALSE(r.v().dp_valid);
  TEST_ASSERT_FALSE(r.v().rail_valid);
  TEST_ASSERT_FALSE(r.v().stable);
  TEST_ASSERT_TRUE(r.v().low == Low::Unknown);
  TEST_ASSERT_EQUAL(1, r.reg.listedCount());  // one cause, one alert
  TEST_ASSERT_EQUAL(1, r.rec(AlertId::ModbusComm).count);
  r.bus = true;
  r.run(0.5);
  TEST_ASSERT_FALSE(r.v().p[0].valid);  // not at the first good read
  r.run(1.5);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::None);
  TEST_ASSERT_FALSE(r.active(AlertId::ModbusComm));
}

// One good read every 1.5 s is a failing bus, not one that fails and recovers each time.
void test_sparse_reads_do_not_flap() {
  Rig r;
  r.run(2);
  for (int i = 0; i < 10; ++i) {
    r.bus = false;
    r.run(1.48);
    r.bus = true;
    r.pass();
    TEST_ASSERT_FALSE(r.v().p[0].valid);
  }
  TEST_ASSERT_EQUAL(1, r.rec(AlertId::ModbusComm).count);
}

// Reads succeed but nothing ever changes: the module has stopped converting (RISK-1).
void test_frozen_module() {
  Rig r;
  r.run(5);
  r.frozen = true;
  r.run(9);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::Modbus);
  TEST_ASSERT_EQUAL_STRING("Waveshare readings frozen", r.rec(AlertId::ModbusComm).reason);
  r.frozen = false;
  r.run(2);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  TEST_ASSERT_FALSE(r.active(AlertId::ModbusComm));
}

void test_frozen_limit_is_a_setting() {
  Rig r;
  r.cfg.set(Key::AiFrozenS, 60);
  r.run(5);
  r.frozen = true;
  r.run(58);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  r.run(3);
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::Modbus);
  Rig s;
  s.cfg.set(Key::AiFrozenS, 5);
  s.run(5);
  s.frozen = true;
  s.run(6);
  TEST_ASSERT_TRUE(s.v().p[0].fault == Fault::Modbus);
}

void test_rail_out_of_window() {
  for (double bad : {0.0, 4400.0, 5600.0}) {
    Rig r;
    r.run(5);
    r.rail = bad;
    if (bad == 0) r.raw1 = r.raw2 = 0;
    r.pass();  // invalid at once
    for (const pressure::Channel& c : r.v().p) {
      TEST_ASSERT_FALSE(c.valid);
      TEST_ASSERT_TRUE(c.fault == Fault::Rail);
    }
    TEST_ASSERT_TRUE(r.v().rail_valid);  // it's what's wrong, so it's shown
    r.run(0.5);
    TEST_ASSERT_EQUAL(0, r.reg.listedCount());
    r.run(20);  // and a dead rail's constant zeros aren't a frozen module
    TEST_ASSERT_TRUE(r.active(AlertId::TransducerRail));
    TEST_ASSERT_EQUAL(1, r.reg.listedCount());
    r.rail = 5000;
    r.raw1 = r.raw2 = -1;
    r.run(3);
    TEST_ASSERT_TRUE(r.v().p[0].valid);
    TEST_ASSERT_FALSE(r.active(AlertId::TransducerRail));
  }
}

void test_rail_window_edges() {
  for (double good : {4500.0, 5500.0}) {
    Rig r;
    r.rail = good;
    r.run(2);
    TEST_ASSERT_TRUE(r.v().p[0].valid);
  }
  for (double bad : {4499.0, 5501.0}) {
    Rig r;
    r.rail = bad;
    r.run(2);
    TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::Rail);
  }
}

void test_sensor_faults() {
  Rig r;
  r.run(5);
  r.raw1 = 100;  // open, or short to ground
  r.run(0.9);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 50.0f, r.v().p[0].min);  // held out, not averaged in
  r.run(1);
  TEST_ASSERT_FALSE(r.v().p[0].valid);
  TEST_ASSERT_TRUE(r.v().p[0].fault == Fault::OpenOrShortLow);
  TEST_ASSERT_TRUE(r.v().p[1].valid);  // that channel only
  TEST_ASSERT_FALSE(r.v().dp_valid);
  TEST_ASSERT_TRUE(r.rec(AlertId::PressureSensorP1).severity == Severity::Alarm);
  TEST_ASSERT_FALSE(r.active(AlertId::LowPressure));
  r.raw2 = 4900;
  r.run(2);
  TEST_ASSERT_TRUE(r.v().p[1].fault == Fault::ShortHigh);
  TEST_ASSERT_TRUE(r.rec(AlertId::PressureSensorP2).severity == Severity::Warning);
  r.raw1 = r.raw2 = -1;
  r.run(0.5);
  TEST_ASSERT_FALSE(r.v().p[0].valid);
  r.run(1.5);
  TEST_ASSERT_TRUE(r.v().dp_valid);
  TEST_ASSERT_FALSE(r.active(AlertId::PressureSensorP1));
  TEST_ASSERT_FALSE(r.active(AlertId::PressureSensorP2));
}

// A glitch shorter than 1 s is neither a fault nor low pressure.
void test_sensor_glitch() {
  Rig r;
  r.run(5);
  r.raw1 = 0;
  r.run(0.8);
  r.raw1 = -1;
  r.run(10);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 50.0f, r.v().p[0].min);
}

// A wire that fails slowly passes through the low range on its way to open.
void test_failing_wire_is_not_low_pressure() {
  Rig r;
  r.run(5);
  for (int mv = 2500; mv > 0; mv -= 250) {
    r.raw1 = mv;
    r.run(0.08);
  }
  r.raw1 = 0;
  r.run(5);
  TEST_ASSERT_TRUE(r.active(AlertId::PressureSensorP1));
  TEST_ASSERT_FALSE(r.reg.listed(AlertId::LowPressure));

  Rig i;  // low, open, low again: the open time isn't time spent low
  i.run(5);
  i.raw1 = 750;
  i.run(0.5);
  i.raw1 = 0;
  i.run(0.8);
  i.raw1 = 750;
  i.run(0.4);
  i.raw1 = -1;
  i.run(5);
  TEST_ASSERT_EQUAL(0, i.reg.listedCount());
}

// --- statistics (FR-P5, FR-P6) -------------------------------------------------------------

void test_statistics() {
  Rig r;
  r.run(3);
  TEST_ASSERT_TRUE(std::isnan(r.v().p[0].slope));  // under half the window
  r.run(17);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, r.v().p[0].slope);
  r.p2 = 40;
  r.ramp(70, 40);  // 0.5 psi/s
  const View v = r.v();
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.5f, v.p[0].slope);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 70.0f, v.p[0].psi);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, 67.5f, v.p[0].mean);
  TEST_ASSERT_FLOAT_WITHIN(0.4f, 65.1f, v.p[0].min);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 70.0f, v.p[0].max);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 10.0f, v.dp);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 10.0f, v.dp_mean);
  TEST_ASSERT_FALSE(v.stable);
}

void test_window_width_follows_the_setting() {
  Rig r;
  r.cfg.set(Key::PWindowS, 2);
  r.ramp(70, 40);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 69.5f, r.v().p[0].mean);
  r.cfg.set(Key::PWindowS, 60);
  r.run(10);
  r.ramp(40, 60);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, -0.5f, r.v().p[0].slope);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 55.0f, r.v().p[0].mean);
}

// Only changed values count (FR-P1), but a level that stops changing keeps its value.
void test_unchanged_level_holds() {
  Rig r;
  r.cfg.set(Key::PWindowS, 2);
  r.run(5);
  r.frozen = true;
  r.run(6);
  TEST_ASSERT_TRUE(r.v().p[0].valid);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 50.0f, r.v().p[0].mean);
  TEST_ASSERT_EQUAL_FLOAT(r.v().p[0].psi, r.v().p[0].min);
}

void test_tick_wrap() {
  Rig r(nullptr, 0xFFFFFFFFu - 30000);
  r.p1 = 51;
  r.run(200);  // wraps at 30 s
  TEST_ASSERT_TRUE(r.v().stable);
  TEST_ASSERT_EQUAL(1, r.v().zero_events);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, r.v().p[0].slope);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
}

// --- auto-zero (FR-P7) ---------------------------------------------------------------------

void test_auto_zero_with_droplet() {
  Rig r;
  r.p1 = 51.5;
  r.droplet(0.0f);
  r.run(58);
  TEST_ASSERT_FALSE(r.v().stable);
  TEST_ASSERT_FALSE(r.v().have_offset);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 1.5f, r.v().dp_mean);  // uncorrected
  r.run(4);
  TEST_ASSERT_TRUE(r.v().stable);
  TEST_ASSERT_TRUE(r.v().have_offset);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 1.5f, r.v().dp_offset);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.0f, r.v().dp_mean);  // the whole window, at once
  r.run(1800);
  TEST_ASSERT_EQUAL(1, r.v().zero_events);  // one per quiet period
}

void test_auto_zero_without_droplet() {
  Rig r;
  r.run(178);
  TEST_ASSERT_TRUE(r.v().stable);
  TEST_ASSERT_FALSE(r.v().have_offset);
  r.run(4);
  TEST_ASSERT_TRUE(r.v().have_offset);
}

// Droplet going stale part-way: its idle time doesn't count, the longer dwell does.
void test_droplet_coming_and_going() {
  Rig r;
  r.droplet(0.0f);
  r.run(50);
  r.in.droplet_fresh = false;
  r.run(60);
  r.droplet(0.0f);
  r.run(55);  // 165 s still, the last 55 confirmed
  TEST_ASSERT_FALSE(r.v().have_offset);
  r.run(7);
  TEST_ASSERT_TRUE(r.v().have_offset);

  Rig n;
  n.droplet(NAN);  // fresh, but no interval to derive a flow from yet
  n.run(70);
  TEST_ASSERT_FALSE(n.v().have_offset);
}

void test_no_auto_zero_during_a_draw() {
  struct Case {
    Pump  pump;
    bool  fresh;
    float gpm;
  };
  for (const Case& c : {Case{Pump::On, true, 0}, Case{Pump::Unknown, true, 0},
                        Case{Pump::Unknown, false, 0}, Case{Pump::Off, true, 0.05f}}) {
    Rig r;
    r.in = Inputs{c.pump, c.fresh, c.gpm};
    r.run(400);
    TEST_ASSERT_TRUE(r.v().stable);
    TEST_ASSERT_FALSE(r.v().have_offset);
  }
  Rig r;  // below the deadband, and negative idle noise, are no draw
  r.droplet(0.04f);
  r.run(30);
  r.droplet(-0.02f);
  r.run(32);
  TEST_ASSERT_TRUE(r.v().have_offset);
}

// The dwell starts again after a draw, and each quiet period gives one event.
void test_draw_restarts_the_dwell() {
  Rig r;
  r.droplet(0.0f);
  r.run(50);
  r.droplet(2.0f);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().draw);
  r.droplet(0.0f);
  r.run(55);
  TEST_ASSERT_FALSE(r.v().have_offset);
  r.run(7);
  TEST_ASSERT_EQUAL(1, r.v().zero_events);
  r.droplet(2.0f);
  r.run(2);
  r.droplet(0.0f);
  r.run(62);
  TEST_ASSERT_EQUAL(2, r.v().zero_events);
}

// An unmetered draw shows only as falling pressure.
void test_falling_pressure_is_not_stable() {
  Rig r;
  r.ramp(45, 300);  // 1 psi/min
  TEST_ASSERT_FALSE(r.v().stable);
  TEST_ASSERT_FALSE(r.v().have_offset);
}

void test_stable_band_is_a_setting() {
  Rig wide;
  wide.cfg.set(Key::PStableBandPsi, 3);
  wide.ramp(48, 120);  // 1 psi/min: 2 psi in all
  TEST_ASSERT_TRUE(wide.v().stable);
  wide.cfg.set(Key::PStableBandPsi, 0.5);  // takes effect at the next sample
  wide.run(1);
  TEST_ASSERT_FALSE(wide.v().stable);
  Rig narrow;
  narrow.ramp(49.65, 70);
  TEST_ASSERT_TRUE(narrow.v().stable);  // 0.35 psi plus noise, inside the default
  Rig n2;
  n2.cfg.set(Key::PStableBandPsi, 0.2);
  n2.ramp(49.65, 70);
  TEST_ASSERT_FALSE(n2.v().stable);
}

void test_fault_restarts_the_dwell() {
  Rig r;
  r.droplet(0.0f);
  r.run(50);
  r.raw2 = 0;
  r.run(0.2);
  r.raw2 = -1;
  r.run(50);
  TEST_ASSERT_FALSE(r.v().stable);
  TEST_ASSERT_FALSE(r.v().have_offset);
}

void test_implausible_zero_is_refused() {
  Rig r;  // filters isolated and drained: P2 at 0
  r.p2 = 0;
  r.run(400);
  TEST_ASSERT_FALSE(r.v().have_offset);
  Rig d;  // the whole system drained
  d.p1 = d.p2 = 1;
  d.run(400);
  TEST_ASSERT_FALSE(d.v().have_offset);
}

void test_largest_offset_is_a_setting() {
  for (double max : {5.0, 8.0}) {
    Rig r;
    r.cfg.set(Key::PAutozeroMaxPsi, max);
    r.p1 = 56;  // 6 psi apart
    r.run(200);
    TEST_ASSERT_EQUAL(max > 6, r.v().have_offset);
  }
  Rig t;
  t.cfg.set(Key::PAutozeroMaxPsi, 1);
  t.p1 = 51.5;
  t.run(200);
  TEST_ASSERT_FALSE(t.v().have_offset);
}

namespace {
void zero_at(Rig& r, double dp) {
  r.droplet(2.0f);
  r.p1 = r.p2 + dp;
  r.run(2);
  r.droplet(0.0f);
  r.run(62);
}
}  // namespace

void test_rolling_median() {
  Rig r;
  r.cfg.set(Key::PAutozeroN, 5);
  zero_at(r, 1.0);
  zero_at(r, 3.0);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 2.0f, r.v().dp_offset);
  zero_at(r, 1.2);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 1.2f, r.v().dp_offset);  // the outlier doesn't move it
  for (int i = 0; i < 4; ++i) zero_at(r, -1.0);
  TEST_ASSERT_EQUAL(5, r.v().offsets);
  TEST_ASSERT_EQUAL(7, r.v().zero_events);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, -1.0f, r.v().dp_offset);  // the early ones have left
}

void test_history_is_bounded() {
  Rig r;
  r.cfg.set(Key::PAutozeroN, 100);
  r.cfg.set(Key::PAutozeroDwellS, 30);
  for (int i = 0; i < 103; ++i) zero_at(r, i < 52 ? 1.0 : 2.0);
  TEST_ASSERT_EQUAL(103, r.v().zero_events);
  TEST_ASSERT_EQUAL(100, r.v().offsets);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 2.0f, r.v().dp_offset);  // 49 at 1, 51 at 2
  TEST_ASSERT_TRUE(r.p.flush(r.now()));
  Rig full(&r.nvs, 1000, &r.cfg);
  TEST_ASSERT_EQUAL(100, full.v().offsets);
}

void test_history_survives_a_restart() {
  FakeNvs nvs;
  Rig     a(&nvs);
  zero_at(a, 1.5);
  TEST_ASSERT_EQUAL(1, a.p.commits());  // the first is saved at once
  zero_at(a, -0.5);
  TEST_ASSERT_EQUAL(1, a.p.commits());  // later ones hourly
  TEST_ASSERT_TRUE(a.p.flush(a.now()));
  TEST_ASSERT_EQUAL(2, a.p.commits());
  Rig b(&nvs);
  TEST_ASSERT_EQUAL(2, b.v().offsets);
  TEST_ASSERT_EQUAL_FLOAT(a.v().dp_offset, b.v().dp_offset);
  zero_at(b, 0.5);
  b.droplet(2.0f);
  b.run(3600);
  TEST_ASSERT_EQUAL(1, b.p.commits());

  for (size_t i = 0; i < nvs.m[Pipeline::kKey].size(); ++i) {  // any damaged byte: empty
    FakeNvs bad = nvs;
    bad.m[Pipeline::kKey][i] ^= 0x10;
    Rig c(&bad);
    TEST_ASSERT_FALSE(c.v().have_offset);
  }
  FakeNvs cut;
  cut.m[Pipeline::kKey] = {'A', 'Q', 'A'};
  Rig c(&cut);
  TEST_ASSERT_FALSE(c.v().have_offset);
}

// Old offsets belong to the old calibration, running or across a restart.
void test_calibration_clears_the_history() {
  FakeNvs nvs;
  Rig     a(&nvs);
  zero_at(a, 1.5);
  config::Config other = a.cfg;
  ChannelCal     c{};
  c.n      = 1;
  c.pts[0] = {0.5f, 1.0f};
  other.setCalibration(1, c);
  Rig b(&nvs, 1000, &other);
  TEST_ASSERT_FALSE(b.v().have_offset);
  a.cfg.set(Key::Buzzer, 1);  // any other setting leaves it
  a.run(1);
  TEST_ASSERT_TRUE(a.v().have_offset);
  a.cal(0, {{0.5f, 1.0f}});
  a.run(1);
  TEST_ASSERT_FALSE(a.v().have_offset);
  Rig d(&nvs, 1000, &a.cfg);
  TEST_ASSERT_FALSE(d.v().have_offset);
}

void test_forget() {  // FR-C9
  FakeNvs nvs;
  Rig     a(&nvs);
  zero_at(a, 1.5);
  TEST_ASSERT_TRUE(a.p.forget(a.now()));
  TEST_ASSERT_FALSE(a.v().have_offset);
  Rig b(&nvs);
  TEST_ASSERT_FALSE(b.v().have_offset);
  // With the calibration cleared in the same step, nothing from the old one is left either.
  a.cal(0, {{0.5f, 10.0f}});
  a.run(15);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, a.v().p[0].psi, a.v().p[0].min);
  a.cal(0, {});
  a.p.forget(a.now());
  TEST_ASSERT_FLOAT_WITHIN(0.3f, static_cast<float>(a.p1), a.v().p[0].psi);
  a.run(1);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, static_cast<float>(a.p1), a.v().p[0].max);
}

// --- low pressure (FR-P9) -------------------------------------------------------------------

void test_low_pressure_levels() {
  Rig r;
  r.in.pump = Pump::On;
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Ok);
  r.ramp(14, 30);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Warning);
  TEST_ASSERT_TRUE(r.rec(AlertId::LowPressure).severity == Severity::Warning);
  const uint32_t seq = r.reg.notifySeq();
  r.ramp(11, 10);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  TEST_ASSERT_TRUE(r.rec(AlertId::LowPressure).severity == Severity::Alarm);
  TEST_ASSERT_EQUAL(seq + 1, r.reg.notifySeq());
  r.ramp(12.5, 5);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);  // within 1 psi of the threshold
  r.ramp(14, 5);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Warning);
  TEST_ASSERT_TRUE(r.active(AlertId::LowPressure));
  r.ramp(50, 20);
  TEST_ASSERT_TRUE(r.v().low == Low::Ok);
  TEST_ASSERT_FALSE(r.active(AlertId::LowPressure));
  TEST_ASSERT_TRUE(r.reg.listed(AlertId::LowPressure));  // latched until acknowledged
  r.reg.ack(AlertId::LowPressure, alerts::AckSource::Remote, r.now());
  TEST_ASSERT_FALSE(r.reg.listed(AlertId::LowPressure));
}

void test_brief_dip_is_not_low_pressure() {
  Rig r;
  r.run(5);
  r.p1 = 8;
  r.run(0.6);
  r.p1 = 50;
  r.run(5);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
}

void test_low_pressure_hold_is_a_setting() {
  Rig r;
  r.cfg.set(Key::LpHoldS, 10);
  r.run(5);
  r.p1 = 8;
  r.run(9);
  TEST_ASSERT_TRUE(r.v().low == Low::Ok);
  TEST_ASSERT_EQUAL(0, r.reg.listedCount());
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  r.p1 = 50;  // and it holds as long on the way out
  r.run(9);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  r.run(2);
  TEST_ASSERT_TRUE(r.v().low == Low::Ok);
}

void test_low_at_boot() {
  Rig r;
  r.p1 = r.p2 = 11;
  r.run(3);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  TEST_ASSERT_EQUAL(1, r.rec(AlertId::LowPressure).count);
}

void test_pressure_switch_tripped() {
  Rig r;
  r.run(2);
  r.in.pump = Pump::On;
  r.ramp(9, 30);
  r.run(90);  // low, but the pump is drawing current
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  r.in.pump = Pump::Off;
  r.run(58);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  r.run(4);
  TEST_ASSERT_TRUE(r.v().low == Low::Tripped);
  TEST_ASSERT_TRUE(r.active(AlertId::PressureSwitchTripped));
  r.in.pump = Pump::Unknown;  // the branch fuse: nothing says it was reset
  r.run(5);
  TEST_ASSERT_TRUE(r.v().low == Low::Tripped);
  r.in.pump = Pump::On;  // reset at the switch
  r.run(1);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  TEST_ASSERT_FALSE(r.active(AlertId::PressureSwitchTripped));
}

void test_trip_needs_a_known_pump_and_the_cutoff() {
  Rig r;
  r.in.pump = Pump::Unknown;
  r.p1 = r.p2 = 5;
  r.run(200);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  r.in.pump = Pump::Off;  // and the time spent not knowing doesn't count
  r.run(50);
  TEST_ASSERT_TRUE(r.v().low == Low::Alarm);
  Rig h;
  h.p1 = h.p2 = 10.6;  // low, above the cutoff
  h.run(200);
  TEST_ASSERT_TRUE(h.v().low == Low::Alarm);
  h.p1 = 9.9;  // then hovering about it
  h.run(5);
  h.p1 = 10.3;
  h.run(60);
  TEST_ASSERT_TRUE(h.v().low == Low::Tripped);
  h.ramp(20, 10);  // pressure alone also ends it
  TEST_ASSERT_FALSE(h.active(AlertId::PressureSwitchTripped));
}

// Losing the reading says nothing about the pressure: the alerts stay as they were.
void test_alerts_hold_while_unknown() {
  Rig r;
  r.p1 = r.p2 = 5;
  r.run(70);
  TEST_ASSERT_TRUE(r.v().low == Low::Tripped);
  r.bus = false;
  r.run(5);
  TEST_ASSERT_TRUE(r.v().low == Low::Unknown);
  TEST_ASSERT_TRUE(r.active(AlertId::LowPressure));
  TEST_ASSERT_TRUE(r.active(AlertId::PressureSwitchTripped));
  r.bus = true;
  r.p1 = r.p2 = 50;
  r.run(4);
  TEST_ASSERT_TRUE(r.v().low == Low::Ok);
  TEST_ASSERT_FALSE(r.active(AlertId::LowPressure));
  TEST_ASSERT_FALSE(r.active(AlertId::PressureSwitchTripped));
}

void test_stop_resolves_everything() {
  Rig r;
  r.p1 = r.p2 = 5;
  r.raw2 = 0;
  r.run(70);
  r.bus = false;
  r.run(3);
  TEST_ASSERT_EQUAL(4, r.reg.listedCount());
  r.p.stop(r.now());
  r.fe.stop(r.now());
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    TEST_ASSERT_FALSE(r.active(static_cast<AlertId>(i)));
  }
  TEST_ASSERT_FALSE(r.v().p[0].valid);
  r.bus = true;
  r.run(3);  // on again with the condition still there
  TEST_ASSERT_TRUE(r.active(AlertId::LowPressure));
  TEST_ASSERT_TRUE(r.active(AlertId::PressureSensorP2));
}

// The `pressure` setting decides what the registry does with them (FR-C8).
void test_features_gate_the_alerts() {
  using config::Feature;
  using config::FeatureMode;
  for (FeatureMode m : {FeatureMode::Off, FeatureMode::Observe, FeatureMode::On}) {
    Rig r;
    r.cfg.setFeature(Feature::Pressure, m);
    features::apply(r.cfg, r.reg, r.now());
    r.p1 = r.p2 = 5;
    r.run(70);
    TEST_ASSERT_EQUAL(m == FeatureMode::Off ? 0 : 2, r.reg.listedCount());
    TEST_ASSERT_EQUAL(m == FeatureMode::On ? 2 : 0, r.reg.notifySeq());
  }
}

// --- feed and publishing ----------------------------------------------------------------------

void test_next_frame() {
  modbus::View  v;
  analog::Frame f{};
  uint32_t      seen = 0;
  TEST_ASSERT_FALSE(analog::next_frame(v, &seen, &f));
  v.have       = true;
  v.ok         = 1;
  v.read_ok_ms = 1234;
  v.fresh      = 0x05;
  v.regs[2]    = 4994;
  TEST_ASSERT_TRUE(analog::next_frame(v, &seen, &f));
  TEST_ASSERT_EQUAL(1234, f.t_ms);
  TEST_ASSERT_EQUAL(4994, f.mv[analog::kAiRail]);
  TEST_ASSERT_EQUAL_HEX8(0x05, f.fresh);
  v.timeouts = 1;  // a pass whose read failed
  v.now_ms   = 1300;
  TEST_ASSERT_FALSE(analog::next_frame(v, &seen, &f));
}

void test_publish_gate() {
  pressure::PublishGate g;
  View                  v{};
  v.p[0].valid = v.p[1].valid = v.dp_valid = true;
  v.p[0].psi = v.p[1].psi = 50;
  uint32_t t = 1000;
  TEST_ASSERT_TRUE(g.due(v, 0.5f, t, false));
  g.sent(v, t);
  TEST_ASSERT_FALSE(g.due(v, 0.5f, t + 59999, false));
  TEST_ASSERT_TRUE(g.due(v, 0.5f, t + 60000, false));
  TEST_ASSERT_TRUE(g.due(v, 0.5f, t + 1, true));

  View m     = v;
  m.p[0].psi = 50.4f;
  TEST_ASSERT_FALSE(g.due(m, 0.5f, t + 600, false));
  m.p[0].psi = 50.5f;
  TEST_ASSERT_FALSE(g.due(m, 0.5f, t + 499, false));  // at most 2 a second
  TEST_ASSERT_TRUE(g.due(m, 0.5f, t + 500, false));
  m    = v;
  m.dp = -0.6f;
  TEST_ASSERT_TRUE(g.due(m, 0.5f, t + 500, false));

  m      = v;  // 1 Hz during a draw, moving or not
  m.draw = true;
  TEST_ASSERT_TRUE(g.due(m, 0.5f, t + 1000, false));
  m.p[0].psi = 45;
  TEST_ASSERT_FALSE(g.due(m, 0.5f, t + 999, false));
  m.p[0].valid = false;  // a fault doesn't wait for it
  m.p[0].fault = Fault::OpenOrShortLow;
  TEST_ASSERT_TRUE(g.due(m, 0.5f, t + 500, false));

  m             = v;
  m.zero_events = 1;
  TEST_ASSERT_TRUE(g.due(m, 0.5f, t + 500, false));
}

// A quiet hour sends the heartbeat and little else.
void test_publish_rate_at_rest() {
  Rig                   r;
  pressure::PublishGate g;
  int                   sent = 0;
  for (int i = 0; i < 3600 * 25; ++i) {
    r.pass();
    if (g.due(r.v(), 0.5f, r.t, false)) {
      g.sent(r.v(), r.t);
      ++sent;
    }
  }
  TEST_ASSERT_GREATER_OR_EQUAL(60, sent);
  TEST_ASSERT_LESS_OR_EQUAL(65, sent);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_convert);
  RUN_TEST(test_ratiometric);
  RUN_TEST(test_uncalibrated_is_marked);
  RUN_TEST(test_calibration_change_while_running);
  RUN_TEST(test_nothing_before_the_first_read);
  RUN_TEST(test_stale_modbus);
  RUN_TEST(test_sparse_reads_do_not_flap);
  RUN_TEST(test_frozen_module);
  RUN_TEST(test_frozen_limit_is_a_setting);
  RUN_TEST(test_rail_out_of_window);
  RUN_TEST(test_rail_window_edges);
  RUN_TEST(test_sensor_faults);
  RUN_TEST(test_sensor_glitch);
  RUN_TEST(test_failing_wire_is_not_low_pressure);
  RUN_TEST(test_statistics);
  RUN_TEST(test_window_width_follows_the_setting);
  RUN_TEST(test_unchanged_level_holds);
  RUN_TEST(test_tick_wrap);
  RUN_TEST(test_auto_zero_with_droplet);
  RUN_TEST(test_auto_zero_without_droplet);
  RUN_TEST(test_droplet_coming_and_going);
  RUN_TEST(test_no_auto_zero_during_a_draw);
  RUN_TEST(test_draw_restarts_the_dwell);
  RUN_TEST(test_falling_pressure_is_not_stable);
  RUN_TEST(test_stable_band_is_a_setting);
  RUN_TEST(test_fault_restarts_the_dwell);
  RUN_TEST(test_implausible_zero_is_refused);
  RUN_TEST(test_largest_offset_is_a_setting);
  RUN_TEST(test_rolling_median);
  RUN_TEST(test_history_is_bounded);
  RUN_TEST(test_history_survives_a_restart);
  RUN_TEST(test_calibration_clears_the_history);
  RUN_TEST(test_forget);
  RUN_TEST(test_low_pressure_levels);
  RUN_TEST(test_brief_dip_is_not_low_pressure);
  RUN_TEST(test_low_pressure_hold_is_a_setting);
  RUN_TEST(test_low_at_boot);
  RUN_TEST(test_pressure_switch_tripped);
  RUN_TEST(test_trip_needs_a_known_pump_and_the_cutoff);
  RUN_TEST(test_alerts_hold_while_unknown);
  RUN_TEST(test_stop_resolves_everything);
  RUN_TEST(test_features_gate_the_alerts);
  RUN_TEST(test_next_frame);
  RUN_TEST(test_publish_gate);
  RUN_TEST(test_publish_rate_at_rest);
  return UNITY_END();
}

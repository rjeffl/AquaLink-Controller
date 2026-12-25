// SPDX-License-Identifier: MIT
//
// FW-17: high-rate capture (FR-DX3), from start to download, against a simulated NOR part.

#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "logic/controller.h"
#include "storage/capture.h"
#include "storage/flashlog.h"

using namespace aqualink;
using capture::End;
using capture::Files;
using capture::Refused;
using config::Feature;
using config::FeatureMode;
using storage::kSectorBytes;

void setUp() {}
void tearDown() {}

namespace {

constexpr uint32_t kPartition = 0x1E0000;  // partitions.csv
constexpr int64_t  kUnix      = 1800032400;

// Erase sets 0xFF, write only clears bits. After `budget` bytes the power is off.
class FakeFlash : public storage::FlashRegion {
 public:
  explicit FakeFlash(uint32_t bytes = kPartition) : mem(bytes, 0xA5) {}
  uint32_t size() const override { return static_cast<uint32_t>(mem.size()); }
  bool     read(uint32_t off, void* out, size_t len) override {
    if (off + len > mem.size()) return false;
    std::memcpy(out, mem.data() + off, len);
    return true;
  }
  bool write(uint32_t off, const void* data, size_t len) override {
    check(off, len);
    if (fail_write) return false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
      if (budget == 0) return false;
      if (budget > 0) --budget;
      TEST_ASSERT_EQUAL_MESSAGE(0xFF, mem[off + i], "written twice");
      mem[off + i] = p[i];
    }
    return true;
  }
  bool erase(uint32_t off) override {
    check(off, kSectorBytes);
    if (fail_erase || budget == 0) return false;
    std::memset(mem.data() + off, 0xFF, kSectorBytes);
    ++erases;
    return true;
  }
  void check(uint32_t off, size_t len) {
    ++ops;
    TEST_ASSERT_TRUE_MESSAGE(off >= storage::kCaptureOffset, "the rings' space");
    TEST_ASSERT_TRUE(off + len <= mem.size());
  }
  std::vector<uint8_t> mem;
  long budget = -1;
  bool fail_write = false, fail_erase = false;
  int  erases = 0, ops = 0;
};

// The logic and store tasks around one flash part.
struct Rig {
  FakeFlash&        flash;
  capture::Recorder rec;
  Files             files{flash, storage::kCaptureOffset};
  uint32_t          ms    = 5000;
  uint32_t          up    = 0;
  bool              bus   = true;
  bool              store = true;  // the store task runs
  bool              allow = true;  // no interlock test
  uint32_t          n     = 0;     // frames made

  explicit Rig(FakeFlash& f) : flash(f) { files.begin(rec.pipe()); }
  clock::Now now() const { return clock::Now{ms / 1000, kUnix + ms / 1000, ms}; }
  Refused    start(uint32_t s) { return rec.start(s, true, now()); }
  void       step() {
    ms += 20;
    up += 20;
    if (up % 40 == 0 && bus) {
      analog::Frame f{};
      f.t_ms  = ms;
      f.fresh = static_cast<uint8_t>(n);
      for (int i = 0; i < 8; ++i) f.mv[i] = static_cast<uint16_t>(n * 8 + i);
      ++n;
      rec.sample(f);
    }
    if (up % 500 == 0) rec.tick(ms, now());
    if (store && up % 100 == 0) pass();
  }
  void pass() {
    const int e = flash.erases;
    files.service(rec.pipe(), allow);
    TEST_ASSERT_TRUE(flash.erases - e <= 1);
  }
  void run(uint32_t s) {
    for (uint32_t i = 0; i < s * 50; ++i) step();
  }
  // Until it's saved.
  void settle() {
    for (int i = 0; i < 500 && rec.pipe().active(); ++i) step();
    TEST_ASSERT_TRUE(rec.pipe().idle());
  }
  void one(uint32_t s) {
    TEST_ASSERT_TRUE(start(s) == Refused::No);
    run(s + 1);
    settle();
  }
  const capture::Info& last() const { return files.at(files.count() - 1); }
  std::string          csv(uint32_t id) {
    std::string out;
    if (!files.startRead(id)) return out;
    char   b[192];
    size_t len = 0;
    while (files.nextChunk(b, sizeof b, &len)) {
      TEST_ASSERT_EQUAL(std::strlen(b), len);
      TEST_ASSERT_TRUE(len > 0 && b[len - 1] == '\n');
      out += b;
    }
    TEST_ASSERT_FALSE(files.reading());
    return out;
  }
};

struct Row {
  unsigned t, fresh, mv[8];
};
std::vector<Row> rows(const std::string& csv) {
  std::vector<Row> out;
  size_t           at = 0;
  while (at < csv.size()) {
    const size_t      nl   = csv.find('\n', at);
    const std::string line = csv.substr(at, nl - at);
    at                     = nl + 1;
    Row r;
    if (std::sscanf(line.c_str(), "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u", &r.t, &r.fresh, &r.mv[0], &r.mv[1],
                    &r.mv[2], &r.mv[3], &r.mv[4], &r.mv[5], &r.mv[6], &r.mv[7]) == 10) {
      out.push_back(r);
    }
  }
  return out;
}
bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// Frames in order, 40 ms apart, unchanged.
void check_rows(const std::vector<Row>& r) {
  for (size_t i = 0; i < r.size(); ++i) {
    TEST_ASSERT_EQUAL(i * 40, r[i].t);
    TEST_ASSERT_EQUAL(static_cast<uint16_t>(r[0].mv[0] + i * 8), r[i].mv[0]);
    TEST_ASSERT_EQUAL(r[i].mv[0] / 8 % 256, r[i].fresh);
    TEST_ASSERT_EQUAL(r[i].mv[0] + 7, r[i].mv[7]);
  }
}

}  // namespace

void test_start_to_download() {
  FakeFlash f;
  Rig       r(f);
  char      line[160];
  TEST_ASSERT_TRUE(capture::show(r.rec.view(), 0, line, sizeof line));
  TEST_ASSERT_EQUAL_STRING("capture: none since boot", line);
  TEST_ASSERT_FALSE(capture::show(r.rec.view(), 1, line, sizeof line));
  TEST_ASSERT_TRUE(r.start(capture::kWindowDefaultS) == Refused::No);
  TEST_ASSERT_EQUAL(1, r.rec.view().id);
  r.run(100);
  TEST_ASSERT_TRUE(r.rec.view().running);
  TEST_ASSERT_FALSE(r.files.startRead(1));  // not while it's being saved
  TEST_ASSERT_TRUE(r.files.remove(1, r.rec.pipe()) == Files::Del::Busy);
  r.run(199);
  TEST_ASSERT_TRUE(r.rec.view().running);
  r.run(2);  // its window ends
  TEST_ASSERT_FALSE(r.rec.view().running);
  TEST_ASSERT_TRUE(r.rec.view().end == End::Window);
  TEST_ASSERT_EQUAL(7500, r.rec.view().frames);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.files.count());
  TEST_ASSERT_EQUAL(7500, r.last().frames);
  TEST_ASSERT_EQUAL(40, r.last().sectors);  // nine of these fit
  capture::format(r.last(), line, sizeof line);
  TEST_ASSERT_EQUAL_STRING(
      "1 start=2027-01-15T17:00:05Z window_s=300 s=300.0 frames=7500 dropped=0 end=window", line);
  const std::string csv = r.csv(1);
  TEST_ASSERT_TRUE(has(csv, "#capture 1 start="));
  TEST_ASSERT_TRUE(has(csv, "\nt_ms,fresh,ai1,ai2,ai3,ai4,ai5,ai6,ai7,ai8\n0,"));
  TEST_ASSERT_TRUE(has(csv, "#end rows=7500 bad_pages=0\n"));
  const auto rs = rows(csv);
  TEST_ASSERT_EQUAL(7500, rs.size());
  check_rows(rs);
  TEST_ASSERT_EQUAL(0, r.csv(2).size());
  // A download that's given up can be started again.
  size_t len = 0;
  TEST_ASSERT_TRUE(r.files.startRead(1));
  TEST_ASSERT_TRUE(r.files.nextChunk(line, sizeof line, &len));
  TEST_ASSERT_TRUE(r.files.remove(1, r.rec.pipe()) == Files::Del::Busy);
  r.files.cancelRead();
  TEST_ASSERT_FALSE(r.files.nextChunk(line, sizeof line, &len));
  TEST_ASSERT_EQUAL(7500, rows(r.csv(1)).size());
}

void test_stop_and_second_start() {
  FakeFlash f;
  Rig       r(f);
  TEST_ASSERT_FALSE(r.rec.end(End::Stopped));
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(10);
  TEST_ASSERT_TRUE(r.start(60) == Refused::Busy);
  TEST_ASSERT_EQUAL(1, r.rec.view().id);
  TEST_ASSERT_TRUE(r.rec.view().running);
  r.store = false;
  r.run(1);
  TEST_ASSERT_TRUE(r.rec.end(End::Stopped));
  const uint32_t frames = r.rec.view().frames;
  TEST_ASSERT_TRUE(r.start(60) == Refused::Busy);  // the last of it isn't saved yet
  r.run(5);
  TEST_ASSERT_EQUAL(frames, r.rec.view().frames);
  r.store = true;
  r.settle();
  TEST_ASSERT_EQUAL(frames, r.last().frames);
  TEST_ASSERT_TRUE(r.last().end == End::Stopped);
  TEST_ASSERT_TRUE(r.last().sectors < 5);  // the rest of the window's space is free again
  r.one(5);
  TEST_ASSERT_EQUAL(2, r.last().id);
  TEST_ASSERT_EQUAL(125, rows(r.csv(2)).size());
  TEST_ASSERT_EQUAL(frames, rows(r.csv(1)).size());
  // One that's stopped before its first frame.
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  TEST_ASSERT_TRUE(r.rec.end(End::Stopped));
  r.settle();
  TEST_ASSERT_EQUAL(0, r.last().frames);
  TEST_ASSERT_TRUE(has(r.csv(3), "#end rows=0 bad_pages=0\n"));
}

// The window ends with the Waveshare silent, and a gap shows in the times.
void test_silent_bus() {
  FakeFlash f;
  Rig       r(f);
  TEST_ASSERT_TRUE(r.start(20) == Refused::No);
  r.run(5);
  r.bus = false;
  r.run(5);
  r.bus = true;
  r.run(5);
  r.bus = false;
  r.run(6);
  TEST_ASSERT_TRUE(r.rec.view().end == End::Window);
  r.settle();
  const auto rs = rows(r.csv(1));
  TEST_ASSERT_EQUAL(250, rs.size());
  TEST_ASSERT_EQUAL(0, r.last().dropped);
  TEST_ASSERT_EQUAL(5040, rs[125].t - rs[124].t);
}

// The store task held up for longer than the pipe lasts: counted, and the rest is right.
void test_dropped_frames_are_counted() {
  FakeFlash f;
  Rig       r(f);
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(10);
  r.store = false;
  r.run(20);
  r.store = true;
  r.run(31);
  r.settle();
  const auto rs = rows(r.csv(1));
  TEST_ASSERT_GREATER_THAN(100, r.last().dropped);
  TEST_ASSERT_EQUAL(1500, rs.size() + r.last().dropped);
  TEST_ASSERT_EQUAL(rs.size(), r.last().frames);
  for (const Row& x : rs) TEST_ASSERT_EQUAL(static_cast<uint16_t>(rs[0].mv[0] + x.t / 5), x.mv[0]);
}

// Nothing touches flash during an interlock test of 10 s, and no frame is lost by it.
void test_waits_for_the_interlock_test() {
  FakeFlash f;
  Rig       r(f);
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(13);
  r.allow       = false;
  const int ops = f.ops;
  r.run(11);
  TEST_ASSERT_EQUAL(ops, f.ops);
  r.allow = true;
  r.run(40);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.last().dropped);
  check_rows(rows(r.csv(1)));
  TEST_ASSERT_EQUAL(1500, r.last().frames);
}

void test_full_partition_and_delete() {
  FakeFlash f;
  Rig       r(f);
  // 384 sectors: nine of 5 minutes take 40 each, and 24 are left.
  for (int i = 0; i < 9; ++i) r.one(300);
  TEST_ASSERT_TRUE(r.start(300) == Refused::Full);
  TEST_ASSERT_FALSE(r.rec.view().running);
  const uint32_t room = r.rec.pipe().roomS();
  TEST_ASSERT_EQUAL((24 * 16 - 3) * 12 / 25, room);
  TEST_ASSERT_TRUE(r.start(room + 1) == Refused::Full);
  r.one(room);  // exactly what it says
  TEST_ASSERT_EQUAL(room * 25, r.last().frames);
  TEST_ASSERT_TRUE(r.last().end == End::Window);
  TEST_ASSERT_EQUAL(0, r.rec.pipe().roomS());
  // Nothing old was overwritten.
  for (uint32_t id = 1; id <= 9; ++id) TEST_ASSERT_EQUAL(7500, rows(r.csv(id)).size());
  // One in the middle makes room for one.
  TEST_ASSERT_TRUE(r.files.remove(99, r.rec.pipe()) == Files::Del::NotFound);
  TEST_ASSERT_TRUE(r.files.remove(4, r.rec.pipe()) == Files::Del::Ok);
  TEST_ASSERT_EQUAL(9, r.files.count());
  r.one(300);
  TEST_ASSERT_EQUAL(11, r.last().id);
  check_rows(rows(r.csv(11)));
  TEST_ASSERT_EQUAL(7500, rows(r.csv(5)).size());
  // The same after a restart, and the ids go on.
  Rig b(f);
  TEST_ASSERT_EQUAL(10, b.files.count());
  TEST_ASSERT_EQUAL(0, b.csv(4).size());
  check_rows(rows(b.csv(11)));
  TEST_ASSERT_EQUAL(room * 25, b.files.at(8).frames);
  TEST_ASSERT_EQUAL(12, b.rec.pipe().nextId());
  // All of it goes, and all the space is back.
  while (b.files.count() > 0) {
    TEST_ASSERT_TRUE(b.files.remove(b.files.at(0).id, b.rec.pipe()) == Files::Del::Ok);
  }
  TEST_ASSERT_EQUAL(capture::kWindowMaxS, b.rec.pipe().roomS());
  Rig c(f);
  TEST_ASSERT_EQUAL(0, c.files.count());
  c.one(capture::kWindowMaxS);
  TEST_ASSERT_EQUAL(45000, c.last().frames);
}

void test_too_many_captures() {
  FakeFlash f;
  Rig       r(f);
  for (size_t i = 0; i < capture::kMaxCaptures; ++i) r.one(5);
  TEST_ASSERT_EQUAL(0, r.rec.pipe().roomS());
  TEST_ASSERT_TRUE(r.start(5) == Refused::Full);
  TEST_ASSERT_TRUE(r.files.remove(1, r.rec.pipe()) == Files::Del::Ok);
  TEST_ASSERT_TRUE(r.start(5) == Refused::No);
}

void test_failed_write_and_erase() {
  FakeFlash f;
  Rig       r(f);
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(20);
  f.fail_write = true;
  r.run(3);
  TEST_ASSERT_FALSE(r.rec.view().running);
  TEST_ASSERT_TRUE(r.rec.view().end == End::FlashError);
  r.settle();
  TEST_ASSERT_TRUE(r.last().end == End::FlashError);
  const size_t kept = r.last().frames;
  TEST_ASSERT_TRUE(kept > 450 && kept <= 512);
  check_rows(rows(r.csv(1)));
  TEST_ASSERT_EQUAL(kept, rows(r.csv(1)).size());
  f.fail_write = false;
  r.one(5);  // the next one is fine
  TEST_ASSERT_EQUAL(125, r.last().frames);
  // An erase that fails partway, and one that fails at the start.
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(3);
  f.fail_erase = true;
  r.run(20);
  TEST_ASSERT_TRUE(r.rec.view().end == End::FlashError);
  TEST_ASSERT_EQUAL(3, r.last().id);
  TEST_ASSERT_TRUE(r.last().frames > 100);
  TEST_ASSERT_TRUE(r.start(60) == Refused::No);
  r.run(3);
  TEST_ASSERT_TRUE(r.rec.view().end == End::FlashError);
  r.settle();
  TEST_ASSERT_EQUAL(3, r.files.count());  // nothing of it was saved
  TEST_ASSERT_TRUE(r.files.remove(1, r.rec.pipe()) == Files::Del::Failed);
  TEST_ASSERT_EQUAL(3, r.files.count());
  f.fail_erase = false;
  Rig b(f);
  TEST_ASSERT_EQUAL(3, b.files.count());
  TEST_ASSERT_EQUAL(kept, b.files.at(0).frames);
}

// The power goes after each of many byte counts: what's left is sound, and the space is used again.
void test_power_cut() {
  for (long cut = 1; cut < 20000; cut += 397) {
    FakeFlash f;
    {
      Rig r(f);
      r.one(5);
      TEST_ASSERT_TRUE(r.start(60) == Refused::No);
      f.budget = cut;
      r.run(45);
    }
    f.budget = -1;
    Rig        b(f);
    const bool begun = cut >= 256;  // its first page is whole
    TEST_ASSERT_EQUAL(begun ? 2 : 1, b.files.count());
    TEST_ASSERT_EQUAL(125, rows(b.csv(1)).size());
    if (begun) {
      const auto rs = rows(b.csv(2));
      TEST_ASSERT_EQUAL((cut / 256 - 1) * 12, rs.size());
      TEST_ASSERT_EQUAL(rs.size(), b.last().frames);
      TEST_ASSERT_TRUE(b.last().end == End::Cut);
      TEST_ASSERT_EQUAL(60, b.last().meta.window_s);
      check_rows(rs);
    }
    b.one(30);
    TEST_ASSERT_EQUAL(begun ? 3 : 2, b.last().id);
    check_rows(rows(b.csv(b.last().id)));
    TEST_ASSERT_EQUAL(125, rows(b.csv(1)).size());
    if (begun) TEST_ASSERT_EQUAL((cut / 256 - 1) * 12, rows(b.csv(2)).size());
  }
}

// A page gone bad since: the rest still downloads, and the count says so.
void test_bad_page() {
  FakeFlash f;
  Rig       r(f);
  r.one(20);
  f.mem[storage::kCaptureOffset + 5 * 256 + 40] ^= 1;
  const std::string csv = r.csv(1);
  TEST_ASSERT_EQUAL(488, rows(csv).size());
  TEST_ASSERT_TRUE(has(csv, "#end rows=488 bad_pages=1\n"));
}

void test_no_room_for_captures() {
  FakeFlash f(storage::kCaptureOffset);
  Rig       r(f);
  TEST_ASSERT_EQUAL(0, r.rec.pipe().roomS());
  TEST_ASSERT_TRUE(r.start(5) == Refused::Full);
  r.run(1);
  TEST_ASSERT_EQUAL(0, f.ops);
}

// The millisecond clock wraps in the middle.
void test_clock_wrap() {
  FakeFlash f;
  Rig       r(f);
  r.ms = 0u - 10000u;
  r.one(30);
  check_rows(rows(r.csv(1)));
  TEST_ASSERT_EQUAL(750, r.last().frames);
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
}  // namespace

void test_features_and_restart() {
  FakeFlash              f;
  Files                  files(f, storage::kCaptureOffset);
  FakeNvs                nvs;
  config::Config         cfg;
  alerts::AlertRegistry  reg;
  controller::Controller ctl{cfg, nvs, reg};
  uint32_t               ms = 1000;
  auto now = [&] { return clock::Now{ms / 1000, 0, ms}; };
  ctl.begin(controller::BootReason::PowerOn, storage::LoadReport{}, now());
  TEST_ASSERT_EQUAL_STRING("full", [&] {  // before `store` has looked
    ctl.setFeature(Feature::Pump, FeatureMode::Observe, now());
    return ctl.captureStart(10, now()).reason;
  }());
  files.begin(ctl.capturePipe());
  auto run = [&](uint32_t s) {
    for (uint32_t i = 0; i < s * 25; ++i) {
      ms += 40;
      analog::Frame a{};
      a.t_ms  = ms;
      a.mv[2] = 5000;
      ctl.analogFrame(a);
      if (i % 12 == 0) {
        ctl.tick(controller::DiFrame{0, 0}, now());
        ctl.featureTick(ms, now());
      }
      if (i % 3 == 0) files.service(ctl.capturePipe(), true);
    }
  };
  ctl.setFeature(Feature::Pump, FeatureMode::Off, now());
  const interlock::CmdResult off = ctl.captureStart(60, now());
  TEST_ASSERT_TRUE(off.result == interlock::Result::Rejected);
  TEST_ASSERT_EQUAL_STRING("disabled", off.reason);
  TEST_ASSERT_FALSE(ctl.captureStop());

  ctl.setFeature(Feature::Pump, FeatureMode::Observe, now());
  ctl.setFeature(Feature::Temperature, FeatureMode::Observe, now());
  TEST_ASSERT_TRUE(ctl.captureStart(60, now()).result == interlock::Result::Accepted);
  TEST_ASSERT_EQUAL_STRING("busy", ctl.captureStart(60, now()).reason);
  run(5);
  ctl.setFeature(Feature::Pump, FeatureMode::Off, now());  // one is left
  run(5);
  TEST_ASSERT_TRUE(ctl.snapshot(now()).capture.running);
  TEST_ASSERT_TRUE(ctl.benchDataReset(now()));  // no reason to stop
  TEST_ASSERT_TRUE(ctl.snapshot(now()).capture.running);
  ctl.setFeature(Feature::Temperature, FeatureMode::Off, now());
  TEST_ASSERT_FALSE(ctl.snapshot(now()).capture.running);
  run(1);
  TEST_ASSERT_EQUAL(1, files.count());
  TEST_ASSERT_TRUE(files.at(0).end == End::FeatureOff);
  TEST_ASSERT_EQUAL(250, files.at(0).frames);

  // Before a planned restart, saved in the 500 ms that prepare_restart() waits.
  ctl.setFeature(Feature::Pressure, FeatureMode::On, now());
  TEST_ASSERT_TRUE(ctl.captureStart(60, now()).result == interlock::Result::Accepted);
  run(5);
  ctl.flush(now());
  for (int i = 0; i < 4; ++i) files.service(ctl.capturePipe(), true);
  TEST_ASSERT_TRUE(files.at(1).end == End::Restart);
  TEST_ASSERT_TRUE(ctl.capturePipe().idle());
  TEST_ASSERT_TRUE(ctl.captureStart(60, now()).result == interlock::Result::Accepted);
  run(2);
  TEST_ASSERT_TRUE(ctl.captureStop());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_start_to_download);
  RUN_TEST(test_stop_and_second_start);
  RUN_TEST(test_silent_bus);
  RUN_TEST(test_dropped_frames_are_counted);
  RUN_TEST(test_waits_for_the_interlock_test);
  RUN_TEST(test_full_partition_and_delete);
  RUN_TEST(test_too_many_captures);
  RUN_TEST(test_failed_write_and_erase);
  RUN_TEST(test_power_cut);
  RUN_TEST(test_bad_page);
  RUN_TEST(test_no_room_for_captures);
  RUN_TEST(test_clock_wrap);
  RUN_TEST(test_features_and_restart);
  return UNITY_END();
}

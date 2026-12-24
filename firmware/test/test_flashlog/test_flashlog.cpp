// SPDX-License-Identifier: MIT
//
// FW-11: the flash rings against a simulated NOR part, including power loss at every byte of
// a write, and the outage summary (FR-A2).

#include <unity.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "logic/journal.h"
#include "storage/events.h"
#include "storage/flash_ring.h"
#include "storage/flashlog.h"

using namespace aqualink;
using namespace aqualink::storage;

void setUp() {}
void tearDown() {}

namespace {

// Erase sets 0xFF, write only clears bits. `budget` bytes of programming, then the power is
// off: the write stops part way and everything after it fails until powerUp().
class FakeFlash : public FlashRegion {
 public:
  explicit FakeFlash(uint32_t sectors) : mem(sectors * kSectorBytes, 0xA5), erases(sectors, 0) {}
  uint32_t size() const override { return static_cast<uint32_t>(mem.size()); }
  bool     read(uint32_t off, void* out, size_t len) override {
    if (off + len > mem.size()) return false;
    std::memcpy(out, mem.data() + off, len);
    return true;
  }
  bool write(uint32_t off, const void* data, size_t len) override {
    if (off + len > mem.size() || fail_writes) return false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
      if (budget == 0) return false;
      if (budget > 0) --budget;
      if ((mem[off + i] & p[i]) != p[i]) overwrote = true;  // would need an erase
      mem[off + i] &= p[i];
    }
    return true;
  }
  bool erase(uint32_t off) override {
    if (off % kSectorBytes != 0 || off >= mem.size() || budget == 0) return false;
    if (static_cast<int>(off / kSectorBytes) == bad_sector) return false;
    std::memset(mem.data() + off, 0xFF, kSectorBytes);
    ++erases[off / kSectorBytes];
    return true;
  }
  void powerUp() { budget = -1; }

  std::vector<uint8_t> mem;
  std::vector<int>     erases;
  long                 budget      = -1;
  int                  bad_sector  = -1;
  bool                 fail_writes = false;
  bool                 overwrote   = false;
};

std::string payload(uint32_t i) { return "record " + std::to_string(i) + std::string(i % 37, 'x'); }

bool put(FlashRing& r, uint32_t i) {
  const std::string s = payload(i);
  return r.append(s.data(), s.size());
}

// Every record the ring holds, checked to be in order, unbroken and unchanged.
uint32_t check_all(FlashRing& r) {
  auto     c = r.from(0);
  uint8_t  buf[FlashRing::kMaxPayload];
  size_t   n   = 0;
  uint32_t seq = 0, count = 0, want = r.firstSeq();
  while (r.next(c, buf, sizeof buf, &n, &seq)) {
    TEST_ASSERT_EQUAL_UINT32(want, seq);
    const std::string s = payload(seq);
    TEST_ASSERT_EQUAL(s.size(), n);
    TEST_ASSERT_EQUAL_MEMORY(s.data(), buf, n);
    ++want;
    ++count;
  }
  TEST_ASSERT_EQUAL_UINT32(r.nextSeq(), want);
  return count;
}

Event ev(EventKind k, uint32_t mono, int64_t unix_s = 0, int alert = 0) {
  Event e = make_event(k, clock::Now{mono, unix_s}, "t");
  e.alert = static_cast<uint8_t>(alert);
  return e;
}

constexpr int64_t kT0 = 1780000000;

}  // namespace

void test_ring_starts_on_garbage() {
  FakeFlash f(4);
  FlashRing r(f, 0, 4, 'T');
  TEST_ASSERT_TRUE(r.begin());
  TEST_ASSERT_EQUAL_UINT32(1, r.nextSeq());
  TEST_ASSERT_EQUAL_UINT32(1, r.firstSeq());
  TEST_ASSERT_EQUAL_UINT32(0, check_all(r));
}

void test_ring_survives_reboot() {
  FakeFlash f(4);
  FlashRing r(f, 0, 4, 'T');
  r.begin();
  for (uint32_t i = 1; i <= 20; ++i) TEST_ASSERT_TRUE(put(r, i));
  FlashRing again(f, 0, 4, 'T');
  TEST_ASSERT_TRUE(again.begin());
  TEST_ASSERT_FALSE(again.tornAtBoot());
  TEST_ASSERT_EQUAL_UINT32(21, again.nextSeq());
  TEST_ASSERT_TRUE(put(again, 21));
  TEST_ASSERT_EQUAL_UINT32(21, check_all(again));
  TEST_ASSERT_FALSE(f.overwrote);
}

void test_ring_wraps_evenly() {
  FakeFlash f(4);
  FlashRing r(f, 0, 4, 'T');
  r.begin();
  for (uint32_t i = 1; i <= 5000; ++i) {
    TEST_ASSERT_TRUE(put(r, i));
    if (i % 611 == 0) check_all(r);
  }
  TEST_ASSERT_GREATER_THAN(1, r.firstSeq());
  TEST_ASSERT_GREATER_THAN(3 * kSectorBytes / 64, check_all(r));  // three sectors are always full
  FlashRing again(f, 0, 4, 'T');
  again.begin();
  TEST_ASSERT_EQUAL_UINT32(r.firstSeq(), again.firstSeq());
  TEST_ASSERT_EQUAL_UINT32(5001, again.nextSeq());
  int lo = f.erases[0], hi = f.erases[0];
  for (int e : f.erases) { lo = std::min(lo, e); hi = std::max(hi, e); }
  TEST_ASSERT_LESS_OR_EQUAL(1, hi - lo);
  TEST_ASSERT_FALSE(f.overwrote);
}

// Power fails after every possible number of bytes programmed, across a sector change. What
// was written before is intact, and the ring carries on.
void test_ring_power_loss_at_every_byte() {
  FakeFlash base(3);
  {
    FlashRing r(base, 0, 3, 'T');
    r.begin();
    uint32_t i = 1;
    while (base.erases[0] < 2) put(r, i++);  // past a full lap
    while (base.erases[1] < 2) put(r, i++);
    for (int k = 0; k < 66; ++k) put(r, i++);  // near the end of a sector
  }
  for (long cut = 0; cut < 900; ++cut) {
    FakeFlash f = base;
    FlashRing r(f, 0, 3, 'T');
    r.begin();
    const uint32_t from = r.nextSeq();
    f.budget            = cut;
    uint32_t done       = 0;
    while (f.budget != 0 && put(r, from + done)) ++done;
    f.powerUp();
    FlashRing b(f, 0, 3, 'T');
    TEST_ASSERT_TRUE(b.begin());
    // Everything acknowledged is there; the record being written may or may not be.
    TEST_ASSERT_TRUE(b.nextSeq() == from + done || b.nextSeq() == from + done + 1);
    check_all(b);
    const uint32_t n = b.nextSeq();
    for (uint32_t i = 0; i < 5; ++i) TEST_ASSERT_TRUE(put(b, n + i));
    check_all(b);
    TEST_ASSERT_FALSE(f.overwrote);
  }
}

void test_ring_skips_bad_sector() {
  FakeFlash f(4);
  f.bad_sector = 2;
  FlashRing r(f, 0, 4, 'T');
  r.begin();
  for (uint32_t i = 1; i <= 1000; ++i) TEST_ASSERT_TRUE(put(r, i));
  TEST_ASSERT_GREATER_THAN(0, r.failures());
  TEST_ASSERT_GREATER_THAN(50, check_all(r));
}

void test_ring_corrupt_sector_doesnt_stop_reading() {
  FakeFlash f(4);
  FlashRing r(f, 0, 4, 'T');
  r.begin();
  uint32_t i = 1;
  while (f.erases[3] == 0) put(r, i++);  // sectors 1, 2, 3
  f.mem[2 * kSectorBytes + 60] ^= 0x10;
  auto     c = r.from(0);
  uint8_t  buf[FlashRing::kMaxPayload];
  size_t   n = 0;
  uint32_t seq = 0, last = 0;
  while (r.next(c, buf, sizeof buf, &n, &seq)) {
    TEST_ASSERT_GREATER_THAN(last, seq);
    last = seq;
  }
  TEST_ASSERT_EQUAL_UINT32(r.nextSeq() - 1, last);
}

void test_ring_cursor_follows_and_is_overrun() {
  FakeFlash f(3);
  FlashRing r(f, 0, 3, 'T');
  r.begin();
  for (uint32_t i = 1; i <= 10; ++i) put(r, i);
  auto     c = r.from(8);
  uint8_t  buf[FlashRing::kMaxPayload];
  size_t   n   = 0;
  uint32_t seq = 0;
  for (uint32_t want = 8; want <= 10; ++want) {
    TEST_ASSERT_TRUE(r.next(c, buf, sizeof buf, &n, &seq));
    TEST_ASSERT_EQUAL_UINT32(want, seq);
  }
  TEST_ASSERT_FALSE(r.next(c, buf, sizeof buf, &n, &seq));
  put(r, 11);
  TEST_ASSERT_TRUE(r.next(c, buf, sizeof buf, &n, &seq));
  TEST_ASSERT_EQUAL_UINT32(11, seq);
  for (uint32_t i = 12; i <= 1000; ++i) put(r, i);
  TEST_ASSERT_TRUE(r.next(c, buf, sizeof buf, &n, &seq));
  TEST_ASSERT_EQUAL_UINT32(r.firstSeq(), seq);
}

void test_ring_rejects_bad_sizes() {
  FakeFlash f(4);
  FlashRing r(f, 0, 4, 'T');
  TEST_ASSERT_FALSE(r.append("x", 1));  // before begin()
  r.begin();
  uint8_t big[FlashRing::kMaxPayload + 1] = {};
  TEST_ASSERT_FALSE(r.append(big, sizeof big));
  TEST_ASSERT_FALSE(r.append(big, 0));
  TEST_ASSERT_TRUE(r.append(big, FlashRing::kMaxPayload));
  FlashRing over(f, kSectorBytes, 4, 'T');
  TEST_ASSERT_FALSE(over.begin());
}

void test_ring_dead_flash_fails_quietly() {
  FakeFlash f(4);
  f.fail_writes = true;
  FlashRing r(f, 0, 4, 'T');
  r.begin();
  TEST_ASSERT_FALSE(put(r, 1));
  f.fail_writes = false;
  TEST_ASSERT_TRUE(put(r, 1));
  TEST_ASSERT_EQUAL_UINT32(1, check_all(r));
}

void test_event_round_trip() {
  Event   e = make_event(EventKind::AlertRaise, clock::Now{86412, kT0}, "%s", "uv_fault alarm: x");
  uint8_t b[kEventMaxBytes];
  e.alert        = 3;
  const size_t n = encode_event(e, b, sizeof b);
  Event        d;
  TEST_ASSERT_TRUE(decode_event(b, n, &d));
  TEST_ASSERT_EQUAL_INT64(kT0, d.unix_s);
  TEST_ASSERT_EQUAL_UINT32(86412, d.mono_s);
  TEST_ASSERT_EQUAL(EventKind::AlertRaise, d.kind);
  TEST_ASSERT_EQUAL(3, d.alert);
  TEST_ASSERT_EQUAL_STRING("uv_fault alarm: x", d.text);
  TEST_ASSERT_FALSE(decode_event(b, n - 1, &d));
  const std::string lng(200, 'y');
  e = make_event(EventKind::Command, clock::Now{1, 0}, "%s", lng.c_str());
  TEST_ASSERT_EQUAL(kEventMaxBytes, encode_event(e, b, sizeof b));
  char out[FlashLog::kMaxOut];
  format_event(7, e, out, sizeof out);
  TEST_ASSERT_EQUAL(0, std::strncmp(out, "#7 - up=1 command yyy", 21));
}

void test_outage_simple() {
  OutageScan s;
  s.feed(1, ev(EventKind::Boot, 1, kT0));
  s.feed(2, ev(EventKind::LinkUp, 20, kT0 + 19));
  s.feed(3, ev(EventKind::AlertRaise, 50, kT0 + 49, 4));  // live: not part of it
  TEST_ASSERT_FALSE(s.finish(clock::Now{60, kT0 + 59}).any);
  s.feed(4, ev(EventKind::LinkDown, 100, kT0 + 99));
  s.feed(5, ev(EventKind::AlertRaise, 200, kT0 + 199, 0));
  s.feed(6, ev(EventKind::AlertRaise, 300, kT0 + 299, 0));
  s.feed(7, ev(EventKind::Valve, 301, kT0 + 300));
  const OutageSummary o = s.finish(clock::Now{1900, kT0 + 1899});
  TEST_ASSERT_TRUE(o.any);
  TEST_ASSERT_FALSE(o.truncated);
  TEST_ASSERT_EQUAL_INT64(kT0 + 99, o.start_unix);
  TEST_ASSERT_EQUAL_INT64(1800, o.duration_s);
  TEST_ASSERT_EQUAL_UINT32(4, o.first_seq);
  TEST_ASSERT_EQUAL_UINT32(7, o.last_seq);
  TEST_ASSERT_EQUAL_UINT32(3, o.events);
  TEST_ASSERT_EQUAL(0, o.boots);
  TEST_ASSERT_EQUAL(2, o.raises[0]);
  TEST_ASSERT_EQUAL(0, o.raises[4]);
}

void test_outage_spans_reboot() {
  OutageScan s;
  s.feed(10, ev(EventKind::LinkUp, 20, kT0));
  s.feed(11, ev(EventKind::LinkDown, 100, kT0 + 80));
  s.feed(12, ev(EventKind::Boot, 1, kT0 + 500));
  OutageSummary o = s.finish(clock::Now{30, kT0 + 530});
  TEST_ASSERT_EQUAL_INT64(450, o.duration_s);
  TEST_ASSERT_EQUAL(1, o.boots);
  // No wall clock after the reboot: the length can't be known.
  o = s.finish(clock::Now{30, 0});
  TEST_ASSERT_EQUAL_INT64(-1, o.duration_s);
}

void test_outage_power_loss_while_connected() {
  OutageScan s;
  s.feed(10, ev(EventKind::LinkUp, 20, kT0));
  s.feed(11, ev(EventKind::Uv, 90, kT0 + 70));
  s.feed(12, ev(EventKind::Boot, 1, 0));
  s.feed(13, ev(EventKind::AlertRaise, 1, 0, 5));
  const OutageSummary o = s.finish(clock::Now{31, kT0 + 1000});
  TEST_ASSERT_EQUAL_UINT32(12, o.first_seq);
  TEST_ASSERT_EQUAL_UINT32(2, o.events);
  TEST_ASSERT_EQUAL_INT64(30, o.duration_s);
  TEST_ASSERT_EQUAL_INT64(kT0 + 970, o.start_unix);  // back-dated once the wall is known
}

void test_outage_unacknowledged_stays_open() {
  OutageScan s;
  s.feed(1, ev(EventKind::LinkUp, 20, kT0));
  s.feed(2, ev(EventKind::LinkDown, 100, kT0 + 80));
  s.feed(3, ev(EventKind::LinkDown, 400, kT0 + 380));  // reconnected, but no PUBACK
  const OutageSummary o = s.finish(clock::Now{500, kT0 + 480});
  TEST_ASSERT_EQUAL_INT64(400, o.duration_s);
  TEST_ASSERT_EQUAL_UINT32(2, o.first_seq);
}

void test_outage_start_overwritten() {
  OutageScan s;
  s.feed(900, ev(EventKind::AlertRaise, 100, kT0, 2));
  TEST_ASSERT_TRUE(s.finish(clock::Now{200, kT0 + 100}).truncated);
  OutageScan first;
  first.feed(1, ev(EventKind::Boot, 1, kT0));
  TEST_ASSERT_FALSE(first.finish(clock::Now{20, kT0 + 19}).truncated);
}

// The done-when, on the host: 30 minutes without the broker, a reboot in it, no gap.
void test_flashlog_thirty_minute_outage() {
  FakeFlash f(kEventSectors + kLogSectors);
  {
    FlashLog l(f);
    TEST_ASSERT_TRUE(l.begin());
    l.event(ev(EventKind::Boot, 1, kT0), 0);
    l.event(ev(EventKind::LinkUp, 10, kT0 + 9), 10000);
    l.event(ev(EventKind::LinkDown, 60, kT0 + 59), 60000);
    for (uint32_t t = 70; t < 900; t += 10) l.event(ev(EventKind::Uv, t, kT0 + t - 1), t * 1000);
  }
  FlashLog l(f);
  TEST_ASSERT_TRUE(l.begin());
  l.event(ev(EventKind::Boot, 1, kT0 + 900), 0);
  for (uint32_t t = 10; t < 950; t += 10) l.event(ev(EventKind::Valve, t, kT0 + 899 + t), t * 1000);
  const OutageSummary o = l.outage(clock::Now{960, kT0 + 1859});
  TEST_ASSERT_EQUAL_INT64(1800, o.duration_s);
  TEST_ASSERT_EQUAL(1, o.boots);
  TEST_ASSERT_EQUAL_UINT32(3, o.first_seq);
  TEST_ASSERT_EQUAL_UINT32(o.last_seq - o.first_seq, o.events);  // all but the LinkDown
  const auto st = l.stats();
  TEST_ASSERT_EQUAL_UINT32(0, st.events_dropped);
  TEST_ASSERT_EQUAL_UINT32(1, st.events_first);
  TEST_ASSERT_EQUAL_UINT32(st.events_next - 1, o.last_seq);
}

void test_flashlog_storm_is_bounded() {
  FakeFlash f(kEventSectors + kLogSectors);
  FlashLog  l(f);
  l.begin();
  const std::string line = "1.000 I tag: " + std::string(100, 'z') + "\n";
  constexpr uint32_t kDay = 86400;
  for (uint32_t s = 0; s < kDay; ++s) {
    l.event(ev(EventKind::Command, s), s * 1000);
    l.line(line.data(), line.size(), 0, s * 1000);
  }
  // 100,000 erases at this rate is over 25 years.
  for (int e : f.erases) TEST_ASSERT_LESS_OR_EQUAL(100000 / (25 * 365), e);
  const auto st = l.stats();
  TEST_ASSERT_GREATER_THAN(0, st.events_dropped);
  TEST_ASSERT_GREATER_THAN(0, st.log_dropped);
  // With the budget spent, a safety latch is still recorded, after a note of what wasn't.
  l.event(ev(EventKind::AlertRaise, kDay, 0, 0), kDay * 1000u);
  l.startDump(FlashLog::Which::Events, 1);
  char   out[FlashLog::kMaxOut];
  size_t n = 0;
  TEST_ASSERT_TRUE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_NOT_NULL(std::strstr(out, "alert_raise"));
}

void test_flashlog_dump() {
  FakeFlash f(kEventSectors + kLogSectors);
  FlashLog  l(f);
  l.begin();
  l.line("1.234 I boot: hello\n", 20, 0, 0);
  l.line("2.000 W tag: again\n", 19, 1765029792, 0);
  char   out[FlashLog::kMaxOut];
  size_t n = 0;
  l.startDump(FlashLog::Which::Log, 0);
  TEST_ASSERT_TRUE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_EQUAL_STRING("- 1.234 I boot: hello\n", out);
  TEST_ASSERT_EQUAL(std::strlen(out), n);
  l.line("3.000 I late: not in this dump\n", 31, 0, 0);
  TEST_ASSERT_TRUE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_NOT_NULL(std::strstr(out, "Z 2.000 W tag: again\n"));
  TEST_ASSERT_FALSE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_FALSE(l.dumping());
  l.startDump(FlashLog::Which::Log, 1);
  TEST_ASSERT_TRUE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_NOT_NULL(std::strstr(out, "late"));
  // The longest line fits with its newline.
  const std::string lng = "3.000 I t: " + std::string(148, 'q');
  l.line(lng.data(), lng.size(), 1765029792, 0);
  l.startDump(FlashLog::Which::Log, 1);
  TEST_ASSERT_TRUE(l.nextLine(out, sizeof out, &n));
  TEST_ASSERT_EQUAL(21 + lng.size() + 1, n);
}

void test_line_kept() {
  auto kept = [](const char* s) { return line_kept(s, std::strlen(s)); };
  TEST_ASSERT_TRUE(kept("1.234 I boot: x\n"));
  TEST_ASSERT_TRUE(kept("1.234 E boot: x\n"));
  TEST_ASSERT_FALSE(kept("1.234 D boot: x\n"));
  TEST_ASSERT_FALSE(kept("> I reply\n"));
  TEST_ASSERT_FALSE(kept("\n"));
  TEST_ASSERT_FALSE(kept("12 I"));
}

std::vector<Event> g_events;

void test_journal_alerts_and_states() {
  g_events.clear();
  journal::Journal      j([](const Event& e) { g_events.push_back(e); });
  alerts::AlertRegistry a;
  a.setObserver(&j);
  const clock::Now t{5, kT0};
  a.raise(alerts::AlertId::LampAge, alerts::Severity::Warning, "300 d", t);
  a.raise(alerts::AlertId::LampAge, alerts::Severity::Warning, "301 d", t);  // folded
  a.raise(alerts::AlertId::LampAge, alerts::Severity::Alarm, "365 d", t);
  a.ack(alerts::AlertId::LampAge, alerts::AckSource::Remote, t);
  a.resolve(alerts::AlertId::LampAge, t);
  a.raise(alerts::AlertId::UvFault, alerts::Severity::Alarm, "Not ready", t);
  a.ack(alerts::AlertId::UvFault, alerts::AckSource::Remote, t);  // refused: no event
  a.clearSafety(alerts::AlertId::UvFault, t);
  const EventKind want[] = {EventKind::AlertRaise, EventKind::AlertRaise, EventKind::AlertAck,
                            EventKind::AlertResolve, EventKind::AlertRaise, EventKind::AlertClear};
  TEST_ASSERT_EQUAL(6, g_events.size());
  for (size_t i = 0; i < 6; ++i) TEST_ASSERT_EQUAL(want[i], g_events[i].kind);
  TEST_ASSERT_EQUAL_STRING("uv_fault alarm: Not ready", g_events[4].text);
  TEST_ASSERT_EQUAL(static_cast<uint8_t>(alerts::AlertId::UvFault), g_events[4].alert);

  g_events.clear();
  controller::Snapshot s{};
  j.observe(s);
  j.observe(s);
  TEST_ASSERT_EQUAL(0, g_events.size());
  s.valve.relay = true;
  s.valve.state = interlock::ValveState::Open;
  s.uv.pending_s = 12;  // a countdown isn't an event
  j.observe(s);
  TEST_ASSERT_EQUAL(1, g_events.size());
  TEST_ASSERT_EQUAL(EventKind::Valve, g_events[0].kind);
  s.uv.power = true;
  s.control_mode = config::ControlMode::Auto == s.control_mode ? config::ControlMode::Manual
                                                               : config::ControlMode::Auto;
  j.observe(s);
  TEST_ASSERT_EQUAL(3, g_events.size());
  s.system.locked = true;
  j.observe(s);
  s.system.locked = false;
  j.observe(s);
  TEST_ASSERT_EQUAL(5, g_events.size());
  TEST_ASSERT_EQUAL_STRING("panel=locked", g_events[3].text);
  TEST_ASSERT_EQUAL_STRING("panel=unlocked", g_events[4].text);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_ring_starts_on_garbage);
  RUN_TEST(test_ring_survives_reboot);
  RUN_TEST(test_ring_wraps_evenly);
  RUN_TEST(test_ring_power_loss_at_every_byte);
  RUN_TEST(test_ring_skips_bad_sector);
  RUN_TEST(test_ring_corrupt_sector_doesnt_stop_reading);
  RUN_TEST(test_ring_cursor_follows_and_is_overrun);
  RUN_TEST(test_ring_rejects_bad_sizes);
  RUN_TEST(test_ring_dead_flash_fails_quietly);
  RUN_TEST(test_event_round_trip);
  RUN_TEST(test_outage_simple);
  RUN_TEST(test_outage_spans_reboot);
  RUN_TEST(test_outage_power_loss_while_connected);
  RUN_TEST(test_outage_unacknowledged_stays_open);
  RUN_TEST(test_outage_start_overwritten);
  RUN_TEST(test_flashlog_thirty_minute_outage);
  RUN_TEST(test_flashlog_storm_is_bounded);
  RUN_TEST(test_flashlog_dump);
  RUN_TEST(test_line_kept);
  RUN_TEST(test_journal_alerts_and_states);
  return UNITY_END();
}

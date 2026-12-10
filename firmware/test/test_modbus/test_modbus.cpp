// SPDX-License-Identifier: MIT
//
// FW-10: RTU frames, the polling master and its freshness rule (FR-P1), commissioning
// (PRD §6.2), the console commands and the diag/raw payload (contract §3.10), on the host.
// A fake Waveshare answers behind the Port interface.

#include <ArduinoJson.h>
#include <unity.h>

#include <cstring>
#include <vector>

#include "comms/modbus.h"
#include "comms/modbus_rtu.h"
#include "comms/payloads.h"
#include "service/console_cmd.h"

using namespace aqualink;
using modbus::Commission;
using rtu::Request;
using rtu::Result;

namespace {

std::vector<uint8_t> bytes(std::initializer_list<int> l) {
  std::vector<uint8_t> v;
  for (int b : l) v.push_back(static_cast<uint8_t>(b));
  return v;
}

void append_crc(std::vector<uint8_t>& f) {
  const uint16_t c = rtu::crc16(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(c & 0xFF));
  f.push_back(static_cast<uint8_t>(c >> 8));
}

// A Waveshare 8CH (B) on the far end of the bus. It answers only at its own baud and
// address, and only on the next read() after the request.
struct FakeWaveshare : modbus::Port {
  uint32_t host_baud  = 0;
  uint32_t baud       = 115200;
  uint8_t  addr       = 1;
  uint16_t data[8]    = {};
  uint16_t range[8]   = {};
  uint16_t uart       = 0x0001;  // 9600, no parity
  uint16_t version    = 100;     // V1.00
  bool     echo       = false;   // the transceiver hears its own request
  bool     silent     = false;
  bool     corrupt    = false;   // flip a CRC bit
  bool     baud_now   = false;   // a baud write applies before the reply
  bool     baud_later = false;   // a baud write applies only after a power cycle
  int      writes     = 0;
  std::vector<uint8_t> rx;       // what the host will read

  FakeWaveshare() {
    for (auto& r : range) r = 0;
    range[0] = range[1] = range[2] = range[3] = 2;  // 0-20 mA until commissioned
  }

  void   setBaud(uint32_t b) override { host_baud = b; }
  void   discardInput() override { rx.clear(); }
  size_t read(uint8_t* p, size_t cap) override {
    const size_t n = rx.size() < cap ? rx.size() : cap;
    std::memcpy(p, rx.data(), n);
    rx.erase(rx.begin(), rx.begin() + static_cast<long>(n));
    return n;
  }
  bool write(const uint8_t* p, size_t n) override {
    ++writes;
    if (echo) rx.insert(rx.end(), p, p + n);
    if (silent || host_baud != baud || n != 8 || p[0] != addr) return true;
    if (rtu::crc16(p, 6) != (p[6] | (p[7] << 8))) return true;
    const uint8_t  fc  = p[1];
    const uint16_t reg = static_cast<uint16_t>((p[2] << 8) | p[3]);
    const uint16_t val = static_cast<uint16_t>((p[4] << 8) | p[5]);
    std::vector<uint8_t> f{addr, fc};
    auto exception = [&](uint8_t code) {
      f[1] = static_cast<uint8_t>(fc | 0x80);
      f.push_back(code);
    };
    if (fc == 0x04 && reg == 0 && val == 8) {
      f.push_back(16);
      for (uint16_t d : data) { f.push_back(d >> 8); f.push_back(d & 0xFF); }
    } else if (fc == 0x03 && reg == 0x8000 && val == 1) {
      f.push_back(2); f.push_back(version >> 8); f.push_back(version & 0xFF);
    } else if (fc == 0x03 && reg >= 0x1000 && reg + val <= 0x1008) {
      f.push_back(static_cast<uint8_t>(2 * val));
      for (uint16_t i = 0; i < val; ++i) {
        f.push_back(range[reg - 0x1000 + i] >> 8);
        f.push_back(range[reg - 0x1000 + i] & 0xFF);
      }
    } else if (fc == 0x06 && reg >= 0x1000 && reg < 0x1008 && val <= 4) {
      range[reg - 0x1000] = val;
      f.insert(f.end(), p + 2, p + 6);
    } else if (fc == 0x06 && reg == 0x2000) {
      uart = val;
      f.insert(f.end(), p + 2, p + 6);
      if (baud_now) { baud = 115200; return true; }
      if (!baud_later) baud = 115200;
    } else {
      exception(0x02);
    }
    append_crc(f);
    if (corrupt) f.back() ^= 0x01;
    rx.insert(rx.end(), f.begin(), f.end());
    return true;
  }
};

// One io pass every 40 ms.
void run(modbus::Master& m, uint32_t& now, int passes) {
  for (int i = 0; i < passes; ++i) {
    m.tick(now);
    now += 40;
  }
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- frames --------------------------------------------------------------------------------

void test_crc_matches_wiki_examples() {
  // Waveshare wiki: "01 06 10 00 00 02 0C CB", "00 06 20 00 00 05 43 D8", "01 03 02 00 64 B9 AF".
  auto a = bytes({0x01, 0x06, 0x10, 0x00, 0x00, 0x02});
  auto b = bytes({0x00, 0x06, 0x20, 0x00, 0x00, 0x05});
  auto c = bytes({0x01, 0x03, 0x02, 0x00, 0x64});
  TEST_ASSERT_EQUAL_HEX16(0xCB0C, rtu::crc16(a.data(), a.size()));
  TEST_ASSERT_EQUAL_HEX16(0xD843, rtu::crc16(b.data(), b.size()));
  TEST_ASSERT_EQUAL_HEX16(0xAFB9, rtu::crc16(c.data(), c.size()));
}

void test_encode_requests() {
  uint8_t out[8];
  Request w{1, rtu::kWriteSingle, 0x1000, 2};
  TEST_ASSERT_EQUAL(8, rtu::encode(w, out, sizeof out));
  const uint8_t want[] = {0x01, 0x06, 0x10, 0x00, 0x00, 0x02, 0x0C, 0xCB};
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, out, 8);

  Request poll{1, rtu::kReadInput, 0x0000, 8};
  TEST_ASSERT_EQUAL(8, rtu::encode(poll, out, sizeof out));
  TEST_ASSERT_EQUAL_HEX8(0x04, out[1]);
  TEST_ASSERT_EQUAL_HEX8(0x08, out[5]);
  TEST_ASSERT_EQUAL(21, rtu::response_len(poll));

  TEST_ASSERT_EQUAL(0, rtu::encode(Request{1, rtu::kReadInput, 0, 0}, out, sizeof out));
  TEST_ASSERT_EQUAL(0, rtu::encode(Request{1, rtu::kReadInput, 0, 17}, out, sizeof out));
  TEST_ASSERT_EQUAL(0, rtu::encode(Request{1, 0x10, 0, 1}, out, sizeof out));
  TEST_ASSERT_EQUAL(0, rtu::encode(w, out, 7));
}

void test_decode_read_and_errors() {
  Request rq{1, rtu::kReadHolding, 0x8000, 1};
  auto f = bytes({0x01, 0x03, 0x02, 0x00, 0x64, 0xB9, 0xAF});
  uint16_t regs[1] = {};
  uint8_t  exc     = 0;
  for (size_t n = 0; n < f.size(); ++n) {
    TEST_ASSERT_EQUAL(Result::Incomplete, rtu::decode(rq, f.data(), n, regs, &exc));
  }
  TEST_ASSERT_EQUAL(Result::Ok, rtu::decode(rq, f.data(), f.size(), regs, &exc));
  TEST_ASSERT_EQUAL(100, regs[0]);

  auto bad = f;
  bad[6] ^= 0x01;
  TEST_ASSERT_EQUAL(Result::BadCrc, rtu::decode(rq, bad.data(), bad.size(), regs, &exc));

  auto other = f;
  other[0] = 0x02;
  TEST_ASSERT_EQUAL(Result::BadFrame, rtu::decode(rq, other.data(), other.size(), regs, &exc));

  auto count = bytes({0x01, 0x03, 0x04});
  TEST_ASSERT_EQUAL(Result::BadFrame, rtu::decode(rq, count.data(), count.size(), regs, &exc));

  auto ex = bytes({0x01, 0x83, 0x02});
  append_crc(ex);
  TEST_ASSERT_EQUAL(Result::Exception, rtu::decode(rq, ex.data(), ex.size(), regs, &exc));
  TEST_ASSERT_EQUAL(2, exc);
}

void test_decode_write_echo() {
  Request rq{1, rtu::kWriteSingle, 0x2000, 5};
  auto ok = bytes({0x01, 0x06, 0x20, 0x00, 0x00, 0x05});
  append_crc(ok);
  TEST_ASSERT_EQUAL(Result::Ok, rtu::decode(rq, ok.data(), ok.size(), nullptr, nullptr));
  auto wrong = bytes({0x01, 0x06, 0x20, 0x00, 0x00, 0x01});
  append_crc(wrong);
  TEST_ASSERT_EQUAL(Result::BadFrame, rtu::decode(rq, wrong.data(), wrong.size(), nullptr, nullptr));
}

void test_wire_time() {
  TEST_ASSERT_EQUAL(3, rtu::wire_ms(115200, 29));  // PRD §6.3: about 2.5 ms
  TEST_ASSERT_EQUAL(31, rtu::wire_ms(9600, 29));
  TEST_ASSERT_EQUAL(-1, modbus::ws::baud_code(1200));
  TEST_ASSERT_EQUAL(5, modbus::ws::baud_code(115200));
  TEST_ASSERT_EQUAL(1, modbus::ws::baud_code(9600));
}

// --- master --------------------------------------------------------------------------------

void test_poll_every_pass_and_freshness() {
  FakeWaveshare ws;
  modbus::Master m(ws);
  uint32_t now = 1000;
  m.begin(now);
  TEST_ASSERT_EQUAL(115200, ws.host_baud);
  for (int i = 0; i < 8; ++i) ws.data[i] = static_cast<uint16_t>(1000 + i);

  run(m, now, 1);  // sends the first poll
  TEST_ASSERT_FALSE(m.view().have);
  TEST_ASSERT_FALSE(m.view().comm_ok());
  run(m, now, 1);  // collects it, sends the next
  const modbus::View& v = m.view();
  TEST_ASSERT_TRUE(v.have);
  TEST_ASSERT_TRUE(v.comm_ok());
  TEST_ASSERT_EQUAL_HEX8(0xFF, v.fresh);
  TEST_ASSERT_EQUAL(1003, v.regs[3]);
  TEST_ASSERT_EQUAL(1040, v.new_ms[0]);

  // A repeated value isn't new: its age grows while reads succeed (FR-P1, RISK-1).
  ws.data[0] = 2000;
  run(m, now, 25);
  TEST_ASSERT_EQUAL(26, v.ok);
  TEST_ASSERT_EQUAL(27, v.polls);
  TEST_ASSERT_EQUAL(2, v.changes[0]);
  TEST_ASSERT_EQUAL(1, v.changes[1]);
  TEST_ASSERT_EQUAL(0, v.fresh);
  TEST_ASSERT_EQUAL(1000, v.age_ms(1));
  TEST_ASSERT_EQUAL(920, v.age_ms(0));  // changed on the second pass, at 1120
  TEST_ASSERT_EQUAL(0, v.errors());
}

void test_failures_counted_and_comm_lost_after_1s() {
  FakeWaveshare ws;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  run(m, now, 3);
  TEST_ASSERT_TRUE(m.view().comm_ok());

  ws.silent = true;
  run(m, now, 24);  // about 960 ms
  TEST_ASSERT_TRUE(m.view().comm_ok());
  run(m, now, 2);
  TEST_ASSERT_FALSE(m.view().comm_ok());
  TEST_ASSERT_TRUE(m.view().timeouts >= 25);

  ws.silent  = false;
  ws.corrupt = true;
  const uint32_t crc0 = m.view().crc;
  run(m, now, 3);
  TEST_ASSERT_TRUE(m.view().crc > crc0);
  TEST_ASSERT_FALSE(m.view().comm_ok());

  ws.corrupt = false;
  run(m, now, 2);
  TEST_ASSERT_TRUE(m.view().comm_ok());
}

void test_wrong_baud_never_reads() {
  FakeWaveshare ws;
  ws.baud = 9600;  // factory default
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  run(m, now, 30);
  TEST_ASSERT_FALSE(m.view().have);
  TEST_ASSERT_EQUAL(29, m.view().timeouts);
}

void test_echo_is_skipped() {
  FakeWaveshare ws;
  ws.echo = true;
  ws.data[2] = 5170;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  run(m, now, 3);
  TEST_ASSERT_TRUE(m.view().comm_ok());
  TEST_ASSERT_EQUAL(5170, m.view().regs[2]);
  TEST_ASSERT_EQUAL(0, m.view().errors());
}

void test_commission_from_factory() {
  FakeWaveshare ws;
  ws.baud    = 9600;
  ws.version = 102;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  run(m, now, 3);
  TEST_ASSERT_FALSE(m.view().have);

  TEST_ASSERT_TRUE(m.startCommission(9600));
  TEST_ASSERT_FALSE(m.startCommission(9600));
  run(m, now, 1);
  TEST_ASSERT_EQUAL(Commission::Running, m.view().commission);
  TEST_ASSERT_EQUAL(9600, ws.host_baud);
  run(m, now, 20);
  TEST_ASSERT_EQUAL(Commission::Done, m.view().commission);
  TEST_ASSERT_EQUAL_STRING("115200 confirmed", m.view().commission_note);
  TEST_ASSERT_EQUAL(102, m.view().version);
  for (int i = 0; i < 4; ++i) TEST_ASSERT_EQUAL(0, ws.range[i]);
  TEST_ASSERT_EQUAL(0, ws.range[4]);
  TEST_ASSERT_EQUAL_HEX16(0x0005, ws.uart);
  TEST_ASSERT_EQUAL(115200, ws.host_baud);
  TEST_ASSERT_TRUE(m.view().comm_ok());  // back to polling
}

void test_commission_baud_applies_before_reply() {
  FakeWaveshare ws;
  ws.baud     = 9600;
  ws.baud_now = true;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  TEST_ASSERT_TRUE(m.startCommission(9600));
  run(m, now, 20);
  TEST_ASSERT_EQUAL(Commission::Done, m.view().commission);
}

void test_commission_needs_power_cycle() {
  FakeWaveshare ws;
  ws.baud       = 9600;
  ws.baud_later = true;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  TEST_ASSERT_TRUE(m.startCommission(9600));
  run(m, now, 20);
  TEST_ASSERT_EQUAL(Commission::Failed, m.view().commission);
  TEST_ASSERT_NOT_NULL(std::strstr(m.view().commission_note, "power-cycle"));
  TEST_ASSERT_EQUAL(115200, ws.host_baud);

  ws.baud = 115200;  // the power cycle
  run(m, now, 3);
  TEST_ASSERT_TRUE(m.view().comm_ok());
}

void test_commission_no_answer() {
  FakeWaveshare ws;
  ws.baud = 19200;
  modbus::Master m(ws);
  uint32_t now = 0;
  m.begin(now);
  TEST_ASSERT_FALSE(m.startCommission(1200));
  TEST_ASSERT_TRUE(m.startCommission(9600));
  run(m, now, 10);
  TEST_ASSERT_EQUAL(Commission::Failed, m.view().commission);
  TEST_ASSERT_NOT_NULL(std::strstr(m.view().commission_note, "no answer at 9600"));
  TEST_ASSERT_EQUAL(2, ws.range[0]);   // nothing written
  TEST_ASSERT_EQUAL(115200, ws.host_baud);
}

// --- console and payload ----------------------------------------------------------------------

void test_console_modbus() {
  TEST_ASSERT_EQUAL(console::Kind::ModbusShow, console::parse("modbus show").kind);
  const console::Command c = console::parse("modbus commission 9600 confirm");
  TEST_ASSERT_EQUAL(console::Kind::ModbusCommission, c.kind);
  TEST_ASSERT_EQUAL(9600, c.size);
  TEST_ASSERT_EQUAL(console::Kind::Unknown, console::parse("modbus commission 9600").kind);
  TEST_ASSERT_EQUAL(console::Kind::Unknown, console::parse("modbus commission 1200 confirm").kind);
  TEST_ASSERT_EQUAL(console::Kind::Unknown, console::parse("modbus commission x confirm").kind);
  TEST_ASSERT_EQUAL(console::Kind::Unknown, console::parse("modbus").kind);
}

void test_diag_raw_payload() {
  char out[600];
  modbus::View v{};
  size_t n = comms::build_diag_raw(v, 12, 0, out, sizeof out);
  TEST_ASSERT_TRUE(n > 0);
  JsonDocument d;
  TEST_ASSERT_FALSE(deserializeJson(d, out));
  TEST_ASSERT_TRUE(d["regs"][0].isNull());
  TEST_ASSERT_TRUE(d["ratio_p1"].isNull());
  TEST_ASSERT_TRUE(d["sample_age_ms"].isNull());
  TEST_ASSERT_EQUAL(12, d["uptime_s"].as<int>());

  v.have = true;
  v.now_ms = 5000;
  v.regs[0] = 2585;
  v.regs[1] = 517;
  v.regs[2] = 5170;
  v.new_ms[0] = 4960;
  v.new_ms[1] = 4000;
  v.new_ms[2] = 4920;
  v.new_ms[5] = 0;  // not a pressure channel
  v.timeouts = 3;
  v.crc = 1;
  n = comms::build_diag_raw(v, 12, 0, out, sizeof out);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_FALSE(deserializeJson(d, out));
  TEST_ASSERT_EQUAL(8, d["regs"].size());
  TEST_ASSERT_EQUAL(5170, d["regs"][2].as<int>());
  TEST_ASSERT_EQUAL_FLOAT(5.17f, d["volts"][2].as<float>());
  TEST_ASSERT_EQUAL_FLOAT(0.5f, d["ratio_p1"].as<float>());
  TEST_ASSERT_EQUAL_FLOAT(0.1f, d["ratio_p2"].as<float>());
  TEST_ASSERT_EQUAL(1000, d["sample_age_ms"].as<int>());
  TEST_ASSERT_EQUAL(4, d["modbus_errors"].as<int>());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_crc_matches_wiki_examples);
  RUN_TEST(test_encode_requests);
  RUN_TEST(test_decode_read_and_errors);
  RUN_TEST(test_decode_write_echo);
  RUN_TEST(test_wire_time);
  RUN_TEST(test_poll_every_pass_and_freshness);
  RUN_TEST(test_failures_counted_and_comm_lost_after_1s);
  RUN_TEST(test_wrong_baud_never_reads);
  RUN_TEST(test_echo_is_skipped);
  RUN_TEST(test_commission_from_factory);
  RUN_TEST(test_commission_baud_applies_before_reply);
  RUN_TEST(test_commission_needs_power_cycle);
  RUN_TEST(test_commission_no_answer);
  RUN_TEST(test_console_modbus);
  RUN_TEST(test_diag_raw_payload);
  return UNITY_END();
}

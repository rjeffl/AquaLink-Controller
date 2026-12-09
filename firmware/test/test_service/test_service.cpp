// SPDX-License-Identifier: MIT
//
// FW-19: the console's password gate, the signed OTA receiver and the trial boot.

#include <unity.h>

#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

#include "service/auth.h"
#include "service/ota_update.h"
#include "service/trial_boot.h"

using namespace aqualink;

void setUp() {}
void tearDown() {}

// --- auth -----------------------------------------------------------------------------------

void test_equal() {
  TEST_ASSERT_TRUE(auth::equal("hunter22hunter", "hunter22hunter"));
  TEST_ASSERT_FALSE(auth::equal("hunter22hunteR", "hunter22hunter"));
  TEST_ASSERT_FALSE(auth::equal("hunter22", "hunter22hunter"));       // prefix
  TEST_ASSERT_FALSE(auth::equal("hunter22hunter!", "hunter22hunter"));  // longer
  TEST_ASSERT_FALSE(auth::equal("", "hunter22hunter"));
  TEST_ASSERT_FALSE(auth::equal("", ""));  // unset never matches
  TEST_ASSERT_FALSE(auth::equal(nullptr, "x"));
}

void test_unset_password_refuses() {
  auth::Gate g;
  TEST_ASSERT_EQUAL(auth::Result::Unset, g.attempt("", "", 0));
  TEST_ASSERT_EQUAL(auth::Result::Unset, g.attempt("anything", "", 0));
  TEST_ASSERT_FALSE(g.locked(0));
}

void test_lockout_after_three_and_doubles() {
  auth::Gate  g;
  const char* pw = "right-password";
  TEST_ASSERT_EQUAL(auth::Result::Wrong, g.attempt("a", pw, 0));
  TEST_ASSERT_EQUAL(auth::Result::Wrong, g.attempt("b", pw, 1));
  TEST_ASSERT_FALSE(g.locked(1));
  TEST_ASSERT_EQUAL(auth::Result::Wrong, g.attempt("c", pw, 2));
  TEST_ASSERT_TRUE(g.locked(2));
  TEST_ASSERT_EQUAL_UINT32(30, g.lockedForS(2));
  // Even the right password is refused while locked.
  TEST_ASSERT_EQUAL(auth::Result::Locked, g.attempt(pw, pw, 1000));
  const uint32_t t = 2 + auth::kFirstLockMs;
  TEST_ASSERT_FALSE(g.locked(t));
  for (int i = 0; i < 3; ++i) g.attempt("x", pw, t);
  TEST_ASSERT_TRUE(g.locked(t + 2 * auth::kFirstLockMs - 1));
  TEST_ASSERT_FALSE(g.locked(t + 2 * auth::kFirstLockMs));
}

void test_lockout_caps_and_success_resets() {
  auth::Gate  g;
  const char* pw = "right-password";
  uint32_t    t  = 0;
  for (int round = 0; round < 12; ++round) {
    for (int i = 0; i < 3; ++i) g.attempt("x", pw, t);
    TEST_ASSERT_TRUE(g.lockedForS(t) <= auth::kMaxLockMs / 1000);
    t += auth::kMaxLockMs;
  }
  for (int i = 0; i < 3; ++i) g.attempt("x", pw, t);
  TEST_ASSERT_EQUAL_UINT32(auth::kMaxLockMs / 1000, g.lockedForS(t));
  t += auth::kMaxLockMs;
  TEST_ASSERT_EQUAL(auth::Result::Ok, g.attempt(pw, pw, t));
  for (int i = 0; i < 3; ++i) g.attempt("x", pw, t);
  TEST_ASSERT_EQUAL_UINT32(auth::kFirstLockMs / 1000, g.lockedForS(t));
}

void test_wrap_safe() {
  auth::Gate  g;
  const char* pw    = "right-password";
  const uint32_t t0 = 0xFFFFFFFFu - 1000;
  for (int i = 0; i < 3; ++i) g.attempt("x", pw, t0);
  TEST_ASSERT_TRUE(g.locked(t0 + 2000));  // across the millis() wrap
  TEST_ASSERT_FALSE(g.locked(t0 + auth::kFirstLockMs));
}

// --- trial boot -------------------------------------------------------------------------------

void test_trial_boot() {
  using trial::Verdict;
  TEST_ASSERT_EQUAL(Verdict::None, trial::decide(false, false, 0));
  TEST_ASSERT_EQUAL(Verdict::None, trial::decide(false, true, trial::kTrialTimeoutMs));
  TEST_ASSERT_EQUAL(Verdict::Wait, trial::decide(true, false, trial::kTrialTimeoutMs - 1));
  TEST_ASSERT_EQUAL(Verdict::RollBack, trial::decide(true, false, trial::kTrialTimeoutMs));
  TEST_ASSERT_EQUAL(Verdict::MarkGood, trial::decide(true, true, 1000));
  // Reaching the broker late still beats the timeout on the same tick.
  TEST_ASSERT_EQUAL(Verdict::MarkGood, trial::decide(true, true, trial::kTrialTimeoutMs + 5));
}

// --- OTA receiver ---------------------------------------------------------------------------

struct FakeSlot : ota::Slot {
  uint32_t             cap = 3 * 1024 * 1024;
  bool                 begun = false, committed = false, aborted = false;
  bool                 fail_write = false, fail_commit = false;
  std::vector<uint8_t> data;
  uint32_t capacity() const override { return cap; }
  bool begin(uint32_t) override { begun = true; data.clear(); return true; }
  bool write(const uint8_t* p, size_t n) override {
    if (fail_write) return false;
    data.insert(data.end(), p, p + n);
    return true;
  }
  bool commit() override { committed = !fail_commit; return committed; }
  void abort() override { aborted = true; }
};

// A stand-in hash: the byte sum and count, enough to tell images apart.
struct FakeHash : ota::Hash {
  uint64_t sum = 0, count = 0;
  void reset() override { sum = count = 0; }
  void update(const uint8_t* p, size_t n) override {
    for (size_t i = 0; i < n; ++i) sum += p[i];
    count += n;
  }
  void final(uint8_t (&out)[ota::kHashLen]) override {
    std::memset(out, 0, sizeof out);
    std::memcpy(out, &sum, sizeof sum);
    std::memcpy(out + 8, &count, sizeof count);
  }
};

// Accepts a signature whose first 32 bytes equal the hash.
struct FakeVerifier : ota::Verifier {
  bool key = true;
  bool hasKey() const override { return key; }
  bool verify(const uint8_t (&h)[ota::kHashLen], const uint8_t (&s)[ota::kSigLen]) override {
    return std::memcmp(h, s, ota::kHashLen) == 0;
  }
};

std::vector<uint8_t> image(size_t n) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(i * 7 + 3);
  return v;
}

void sign(const std::vector<uint8_t>& img, uint8_t (&sig)[ota::kSigLen]) {
  FakeHash h;
  h.update(img.data(), img.size());
  uint8_t d[ota::kHashLen];
  h.final(d);
  std::memset(sig, 0, sizeof sig);
  std::memcpy(sig, d, sizeof d);
}

struct Rig {
  FakeSlot      slot;
  FakeHash      hash;
  FakeVerifier  ver;
  ota::Receiver rx{slot, hash, ver};
};

void test_parse_sig() {
  uint8_t     s[ota::kSigLen];
  std::string hex;
  for (int i = 0; i < 64; ++i) hex += (i == 0 ? "Ab" : "01");
  TEST_ASSERT_TRUE(ota::parse_sig(hex.c_str(), s));
  TEST_ASSERT_EQUAL_HEX8(0xab, s[0]);
  TEST_ASSERT_EQUAL_HEX8(0x01, s[63]);
  TEST_ASSERT_FALSE(ota::parse_sig(hex.substr(1).c_str(), s));
  hex[5] = 'z';
  TEST_ASSERT_FALSE(ota::parse_sig(hex.c_str(), s));
  TEST_ASSERT_FALSE(ota::parse_sig(nullptr, s));
}

void test_signed_image_commits() {
  Rig     r;
  auto    img = image(100000);
  uint8_t sig[ota::kSigLen];
  sign(img, sig);
  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  // In uneven pieces, with trailing bytes past the image left for the console.
  img.push_back(0xEE);
  size_t off = 0, step = 1;
  while (off < img.size() && r.rx.state() == ota::State::Receiving) {
    const size_t n = std::min(step, img.size() - off);
    off += r.rx.feed(img.data() + off, n, 10);
    step = step * 3 + 1;
  }
  TEST_ASSERT_EQUAL(ota::State::Done, r.rx.state());
  TEST_ASSERT_EQUAL(img.size() - 1, off);  // the extra byte wasn't taken
  TEST_ASSERT_TRUE(r.slot.committed);
  TEST_ASSERT_FALSE(r.slot.aborted);
  TEST_ASSERT_EQUAL(100000, r.slot.data.size());
}

void test_bad_signature_never_commits() {
  Rig     r;
  auto    img = image(100000);
  uint8_t sig[ota::kSigLen];
  sign(img, sig);
  img[5000] ^= 0x01;  // one bit changed after signing
  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  r.rx.feed(img.data(), img.size(), 1);
  TEST_ASSERT_EQUAL(ota::State::Failed, r.rx.state());
  TEST_ASSERT_EQUAL_STRING("bad signature", r.rx.reason());
  TEST_ASSERT_FALSE(r.slot.committed);
  TEST_ASSERT_TRUE(r.slot.aborted);
}

void test_refusals_before_any_write() {
  Rig     r;
  uint8_t sig[ota::kSigLen] = {};
  r.ver.key = false;
  TEST_ASSERT_FALSE(r.rx.begin(100000, sig, 0));
  TEST_ASSERT_EQUAL_STRING("no signing key in this build", r.rx.reason());
  TEST_ASSERT_FALSE(r.slot.begun);
  r.ver.key = true;
  TEST_ASSERT_FALSE(r.rx.begin(1000, sig, 0));  // too small
  TEST_ASSERT_FALSE(r.rx.begin(r.slot.cap + 1, sig, 0));
  TEST_ASSERT_FALSE(r.slot.begun);
  TEST_ASSERT_EQUAL(ota::State::Idle, r.rx.state());
}

void test_stall_cancel_and_write_failure() {
  Rig     r;
  auto    img = image(100000);
  uint8_t sig[ota::kSigLen];
  sign(img, sig);

  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  r.rx.feed(img.data(), 1000, 100);
  r.rx.poll(100 + ota::kStallMs - 1);
  TEST_ASSERT_EQUAL(ota::State::Receiving, r.rx.state());
  TEST_ASSERT_FALSE(r.rx.begin(img.size(), sig, 200));  // one upload at a time
  r.rx.poll(100 + ota::kStallMs);
  TEST_ASSERT_EQUAL(ota::State::Failed, r.rx.state());
  TEST_ASSERT_TRUE(r.slot.aborted);
  TEST_ASSERT_EQUAL(0, r.rx.feed(img.data(), 10, 0));  // ignored once failed

  r.rx.reset();
  r.slot.aborted = false;
  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  r.rx.cancel("session closed");
  TEST_ASSERT_EQUAL_STRING("session closed", r.rx.reason());
  TEST_ASSERT_TRUE(r.slot.aborted);

  r.rx.reset();
  r.slot.fail_write = true;
  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  r.rx.feed(img.data(), 10, 0);
  TEST_ASSERT_EQUAL(ota::State::Failed, r.rx.state());
  TEST_ASSERT_EQUAL_STRING("flash write failed", r.rx.reason());
}

void test_image_check_failure() {
  Rig     r;
  auto    img = image(100000);
  uint8_t sig[ota::kSigLen];
  sign(img, sig);
  r.slot.fail_commit = true;
  TEST_ASSERT_TRUE(r.rx.begin(img.size(), sig, 0));
  r.rx.feed(img.data(), img.size(), 0);
  TEST_ASSERT_EQUAL(ota::State::Failed, r.rx.state());
  TEST_ASSERT_EQUAL_STRING("image check failed", r.rx.reason());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_equal);
  RUN_TEST(test_unset_password_refuses);
  RUN_TEST(test_lockout_after_three_and_doubles);
  RUN_TEST(test_lockout_caps_and_success_resets);
  RUN_TEST(test_wrap_safe);
  RUN_TEST(test_trial_boot);
  RUN_TEST(test_parse_sig);
  RUN_TEST(test_signed_image_commits);
  RUN_TEST(test_bad_signature_never_commits);
  RUN_TEST(test_refusals_before_any_write);
  RUN_TEST(test_stall_cancel_and_write_failure);
  RUN_TEST(test_image_check_failure);
  return UNITY_END();
}

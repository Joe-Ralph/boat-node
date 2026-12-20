#include <unity.h>
#include <initializer_list>
#include "mesh/link_state.h"

static const float GOOD = 0.0f, WEAK = -11.0f;

static void beacon(LinkState& l, uint32_t t, float snr,
                   std::initializer_list<uint16_t> direct = {},
                   std::initializer_list<uint16_t> relayed = {}) {
  uint16_t d[8], r[8]; uint8_t nd = 0, nr = 0;
  for (auto s : direct) d[nd++] = s;
  for (auto s : relayed) r[nr++] = s;
  l.on_beacon(t, snr, true, d, nd, r, nr);
}

void test_starts_isolated() {
  LinkState l;
  TEST_ASSERT_EQUAL((int)LinkPhase::ISOLATED, (int)l.phase(0));
}

void test_beacon_alone_is_not_in_range() {
  LinkState l;
  beacon(l, 1000, GOOD);
  TEST_ASSERT_TRUE(l.beacon_ok(1000));
  TEST_ASSERT_FALSE(l.in_range(1000));
}

void test_beacon_plus_listing_is_in_range() {
  LinkState l;
  l.on_own_send(1, 1000);
  beacon(l, 30000, GOOD, {1});
  TEST_ASSERT_TRUE(l.in_range(30000));
}

void test_weak_beacon_does_not_count() {
  LinkState l;
  l.on_own_send(1, 1000);
  beacon(l, 30000, WEAK, {1});
  TEST_ASSERT_FALSE(l.in_range(30000));
}

void test_three_missed_beacons_drop_out() {
  LinkState l;
  l.on_own_send(1, 1000);
  beacon(l, 30000, GOOD, {1});
  TEST_ASSERT_TRUE(l.in_range(30000 + 90000));
  TEST_ASSERT_FALSE(l.in_range(30000 + BEACON_TIMEOUT_MS + 1));
}

void test_three_unlisted_sends_drop_out_even_with_beacons() {
  LinkState l;
  l.on_own_send(1, 0);
  beacon(l, 30000, GOOD, {1});
  uint32_t t = 30000;
  for (uint16_t s = 2; s <= 4; ++s) {
    l.on_own_send(s, t);
    t += SEND_ACK_WINDOW_MS + 1000;
    beacon(l, t, GOOD);                // land keeps beaconing but never lists us
  }
  TEST_ASSERT_EQUAL(3, l.consecutive_missed());
  TEST_ASSERT_FALSE(l.in_range(t));
  // Land lists us again -> back in range.
  l.on_own_send(5, t);
  beacon(l, t + 30000, GOOD, {5});
  TEST_ASSERT_TRUE(l.in_range(t + 30000));
}

void test_two_misses_keep_in_range() {
  LinkState l;
  l.on_own_send(1, 0);
  beacon(l, 30000, GOOD, {1});
  l.on_own_send(2, 30000);
  l.on_own_send(3, 31000);
  beacon(l, 120000, GOOD);
  TEST_ASSERT_EQUAL(2, l.consecutive_missed());
  TEST_ASSERT_TRUE(l.in_range(120000));
}

void test_relayed_listing_is_receipt_not_in_range() {
  LinkState l;
  l.on_own_send(1, 0);
  beacon(l, 30000, GOOD, {}, {1});     // land got us only through a neighbour
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED, (int)l.phase(30000));
}

void test_relay_receipt_expires_after_five_minutes() {
  LinkState l;
  l.on_relay_receipt(1000);
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED, (int)l.phase(1000 + RELAY_RECEIPT_WINDOW_MS));
  TEST_ASSERT_EQUAL((int)LinkPhase::ISOLATED, (int)l.phase(1000 + RELAY_RECEIPT_WINDOW_MS + 1));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_starts_isolated);
  RUN_TEST(test_beacon_alone_is_not_in_range);
  RUN_TEST(test_beacon_plus_listing_is_in_range);
  RUN_TEST(test_weak_beacon_does_not_count);
  RUN_TEST(test_three_missed_beacons_drop_out);
  RUN_TEST(test_three_unlisted_sends_drop_out_even_with_beacons);
  RUN_TEST(test_two_misses_keep_in_range);
  RUN_TEST(test_relayed_listing_is_receipt_not_in_range);
  RUN_TEST(test_relay_receipt_expires_after_five_minutes);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

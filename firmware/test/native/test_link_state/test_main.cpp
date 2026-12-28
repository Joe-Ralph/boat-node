#include <unity.h>
#include "mesh/link_state.h"

static const float GOOD = 0.0f, WEAK = -11.0f;

static void beacon(LinkState& l, uint32_t t, float snr, bool direct_self = false, bool relayed_self = false) {
  l.on_beacon(t, snr, true, direct_self, relayed_self);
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
  beacon(l, 30000, GOOD, true);
  TEST_ASSERT_TRUE(l.in_range(30000));
}

void test_weak_beacon_does_not_count() {
  LinkState l;
  beacon(l, 30000, WEAK, true);
  TEST_ASSERT_FALSE(l.in_range(30000));
}

void test_three_missed_beacons_drop_out() {
  LinkState l;
  beacon(l, 30000, GOOD, true);
  TEST_ASSERT_TRUE(l.in_range(30000 + 90000));
  TEST_ASSERT_FALSE(l.in_range(30000 + BEACON_TIMEOUT_MS + 1));
}

// Land lists boats in turn, so one listing lasts for many sends, but not for ever.
void test_one_listing_lasts_ten_minutes() {
  LinkState l;
  beacon(l, 30000, GOOD, true);
  uint32_t t = 30000;
  while (t - 30000 < LISTED_WINDOW_MS) { t += 30000; beacon(l, t, GOOD); }
  TEST_ASSERT_TRUE(l.in_range(30000 + LISTED_WINDOW_MS));
  TEST_ASSERT_FALSE(l.in_range(30000 + LISTED_WINDOW_MS + 1));   // land stopped hearing us
  beacon(l, t + 30000, GOOD, true);
  TEST_ASSERT_TRUE(l.in_range(t + 30000));
}

void test_little_margin_is_in_range_but_not_strong() {
  LinkState l;
  beacon(l, 0, -8.0f, true);
  TEST_ASSERT_TRUE(l.in_range(0));
  TEST_ASSERT_FALSE(l.strong(0));
  for (int i = 1; i <= 4; ++i) beacon(l, i * 30000, 2.0f);
  TEST_ASSERT_TRUE(l.strong(120000));
}

void test_relayed_listing_is_receipt_not_in_range() {
  LinkState l;
  beacon(l, 30000, GOOD, false, true);     // land got us only through a neighbour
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
  RUN_TEST(test_one_listing_lasts_ten_minutes);
  RUN_TEST(test_little_margin_is_in_range_but_not_strong);
  RUN_TEST(test_relayed_listing_is_receipt_not_in_range);
  RUN_TEST(test_relay_receipt_expires_after_five_minutes);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

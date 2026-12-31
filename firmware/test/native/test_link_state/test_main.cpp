#include <unity.h>
#include "mesh/link_state.h"
#include "mesh/slots.h"

static const float GOOD = 0.0f, WEAK = -11.0f;

static const uint16_t PI_A = 0xFFF0, PI_B = 0xFFF1;

static void beacon(LinkState& l, uint32_t t, float snr, bool direct_self = false, bool relayed_self = false, uint16_t pi = PI_A) {
  l.on_beacon(t, pi, snr, true, direct_self, relayed_self);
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

// Two Pis on land: each is judged by itself.
void test_a_far_pi_does_not_spoil_a_near_one() {
  LinkState l;
  for (int i = 0; i < 6; ++i) {
    beacon(l, i * 30000, 5.0f, i == 0);
    beacon(l, i * 30000 + 29000, WEAK, false, false, PI_B);
  }
  TEST_ASSERT_TRUE(l.in_range(180000));
  TEST_ASSERT_TRUE(l.strong(180000));
}

void test_heard_by_one_pi_and_hearing_another_is_not_in_range() {
  LinkState l;
  beacon(l, 1000, WEAK, true, false, PI_A);       // A hears us, we hardly hear it
  beacon(l, 2000, GOOD, false, false, PI_B);      // we hear B well, it has not heard us
  TEST_ASSERT_TRUE(l.beacon_ok(2000));
  TEST_ASSERT_FALSE(l.in_range(2000));
  beacon(l, 32000, GOOD, true, false, PI_B);
  TEST_ASSERT_TRUE(l.in_range(32000));
}

void test_goes_by_the_longest_cycle_of_the_pis_it_hears() {
  LinkState l;
  l.on_beacon(0, PI_A, GOOD, true, false, false, 4);
  l.on_beacon(1000, PI_B, GOOD, true, false, false, 2);
  TEST_ASSERT_EQUAL(4, l.cycle(1000));
  l.on_beacon(30000, PI_B, GOOD, true, false, false, 0);     // names none: what it said before holds
  TEST_ASSERT_EQUAL(4, l.cycle(CYCLE_KEPT_MS));
  TEST_ASSERT_EQUAL(2, l.cycle(CYCLE_KEPT_MS + 1));          // A is out of reach by now
  l.on_beacon(CYCLE_KEPT_MS, PI_B, GOOD, true, false, false, 1);
  TEST_ASSERT_EQUAL(1, l.cycle(CYCLE_KEPT_MS + 1));
}

void test_a_pi_not_heard_for_ten_minutes_loses_its_turn() {
  LinkState l;
  beacon(l, 0, WEAK, false, false, PI_B);
  TEST_ASSERT_TRUE(l.turn_heard(1, TURN_KEPT_MS));
  TEST_ASSERT_FALSE(l.turn_heard(0, TURN_KEPT_MS));
  TEST_ASSERT_FALSE(l.turn_heard(1, TURN_KEPT_MS + 1));
}

// A boat that sails past many Pis forgets the one it heard longest ago, never the one it is in range of.
void test_more_pis_than_a_boat_keeps_track_of() {
  LinkState l;
  beacon(l, 0, GOOD, true, false, PI_A);
  for (uint16_t i = 1; i < 12; ++i) {
    beacon(l, i * 1000, WEAK, false, false, PI_A + i);
    TEST_ASSERT_TRUE(l.in_range(i * 1000));
    TEST_ASSERT_TRUE(l.turn_heard(i % LAND_TURNS, i * 1000));
  }
}

// A cycle that a Pi no longer names is not kept alive by its other beacons.
void test_a_cycle_no_longer_named_runs_out() {
  LinkState l;
  l.on_beacon(0, PI_B, GOOD, true, false, false, 6);
  for (uint32_t t = 30000; t <= CYCLE_KEPT_MS + 30000; t += 30000) {
    l.on_beacon(t, PI_B, GOOD, true, false, false, 0);
    l.on_beacon(t + 1000, PI_A, GOOD, true, false, false, 1);
  }
  TEST_ASSERT_EQUAL(1, l.cycle(CYCLE_KEPT_MS + 31000));
}

// A Pi heard long ago must not count as new again when the milliseconds have gone half way round.
void test_after_weeks_an_old_pi_stays_old() {
  LinkState l;
  beacon(l, 1000, GOOD, true, false, PI_B);
  const uint32_t weeks = 0x80000000u + 60000u;
  uint32_t at = 0;
  for (uint32_t t = 0; t < weeks; t += weeks / 64) beacon(l, t, GOOD, true, false, PI_A);
  beacon(l, weeks, GOOD, true, false, PI_A);
  TEST_ASSERT_TRUE(l.last_listed(&at));
  TEST_ASSERT_EQUAL(weeks, at);
  TEST_ASSERT_FALSE(l.listing_old(weeks));
}

// Another frame than a beacon shows when a Pi sends, not that it can be relied on.
void test_a_map_shows_the_turn_only() {
  LinkState l;
  l.on_gateway_heard(1000, PI_B);
  TEST_ASSERT_TRUE(l.turn_heard(1, 2000));
  TEST_ASSERT_FALSE(l.heard_land(2000));
  TEST_ASSERT_FALSE(l.beacon_ok(2000));
}

// Same numbers as the Pi listener's test: one Pi alone keeps 54 boats on 30 s.
void test_other_pis_turns_leave_room_for_fewer_boats() {
  const uint16_t one[4] = {54, 52, 48, 44}, four[4] = {216, 216, 208, 200};
  for (uint8_t turns = 0; turns < 4; ++turns) {
    TEST_ASSERT_EQUAL(1, cycle_for(one[turns], 1, turns));
    TEST_ASSERT_EQUAL(2, cycle_for(one[turns] + 1, 1, turns));
    TEST_ASSERT_EQUAL(4, cycle_for(four[turns], 1, turns));
    TEST_ASSERT_EQUAL(5, cycle_for(four[turns] + 1, 1, turns));
  }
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
  RUN_TEST(test_a_far_pi_does_not_spoil_a_near_one);
  RUN_TEST(test_heard_by_one_pi_and_hearing_another_is_not_in_range);
  RUN_TEST(test_goes_by_the_longest_cycle_of_the_pis_it_hears);
  RUN_TEST(test_a_pi_not_heard_for_ten_minutes_loses_its_turn);
  RUN_TEST(test_more_pis_than_a_boat_keeps_track_of);
  RUN_TEST(test_a_cycle_no_longer_named_runs_out);
  RUN_TEST(test_after_weeks_an_old_pi_stays_old);
  RUN_TEST(test_other_pis_turns_leave_room_for_fewer_boats);
  RUN_TEST(test_a_map_shows_the_turn_only);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

#include <unity.h>
#include "mesh/relay_table.h"

static Location at(int32_t lat) { Location l; l.lat1e7 = lat; l.lon1e7 = lat; l.batt_pc = 60; return l; }

void test_newer_seq_replaces_older_ignored() {
  RelayTable t;
  t.upsert(5, 10, at(1), 0);
  t.upsert(5, 9, at(2), 100);        // older: ignored
  t.upsert(5, 11, at(3), 200);       // newer: replaces
  RelayEntry e[6];
  TEST_ASSERT_EQUAL(1, t.pick(300, e, 6));
  t.sent();
  TEST_ASSERT_EQUAL(11, e[0].seq);
  TEST_ASSERT_EQUAL_INT32(3, e[0].lat1e7);
}

void test_pick_newest_first_and_caps() {
  RelayTable t;
  for (uint16_t s = 1; s <= 8; ++s) t.upsert(s, 1, at(s), 1000 * (9 - s));   // src 8 heard first
  RelayEntry e[6];
  TEST_ASSERT_EQUAL(6, t.pick(20000, e, 6));
  t.sent();
  TEST_ASSERT_EQUAL(1, e[0].src);
  TEST_ASSERT_EQUAL(6, e[5].src);
  TEST_ASSERT_EQUAL(6, t.pick(20000, e, 6));    // the remaining two, then second copies
  t.sent();
  TEST_ASSERT_EQUAL(7, e[0].src);
  TEST_ASSERT_EQUAL(8, e[1].src);
  TEST_ASSERT_EQUAL(1, e[2].src);
}

void test_age_in_four_second_units() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  RelayEntry e[1];
  t.pick(41000, e, 1);
  t.sent();
  TEST_ASSERT_EQUAL(10, e[0].age_4s);
}

void test_gateway_ack_and_newer_overheard_end_rows() {
  RelayTable t;
  t.upsert(5, 3, at(1), 0);
  t.upsert(6, 3, at(1), 0);
  t.on_gateway_ack(5, 3);
  t.on_overheard(6, 4, 1500, 0);              // someone carried something newer
  TEST_ASSERT_EQUAL(0, t.size());
  t.upsert(5, 3, at(1), 1000);       // the same one by another way: not news
  TEST_ASSERT_EQUAL(0, t.size());
  t.upsert(5, 4, at(1), 2000);
  TEST_ASSERT_EQUAL(1, t.size());
}

void test_overheard_once_leaves_a_second_copy_for_last() {
  RelayTable t;
  RelayEntry e[6];
  t.upsert(5, 3, at(1), 0);
  t.upsert(6, 3, at(1), 1000);
  t.on_overheard(5, 3, 1500, 0);
  TEST_ASSERT_EQUAL(1, t.pending(2000));
  TEST_ASSERT_EQUAL(2, t.pick(2000, e, 6));
  t.sent();
  TEST_ASSERT_EQUAL(6, e[0].src);
  TEST_ASSERT_EQUAL(5, e[1].src);
  t.on_overheard(6, 3, 1500, 0);
  TEST_ASSERT_EQUAL(0, t.size());    // both carried twice now
}

void test_age_counts_from_when_it_was_made() {
  RelayTable t;
  RelayEntry e[1];
  t.upsert(5, 3, at(1), 100000, 40000);   // taken over from another carrier, already 40 s old
  t.pick(120000, e, 1);
  t.sent();
  TEST_ASSERT_EQUAL(15, e[0].age_4s);
}

// Boat 5's last two locations got through, boat 6's didn't: 6 first, though 5's is newer.
void test_boat_land_has_waited_for_goes_first() {
  RelayTable t;
  RelayEntry e[2];
  t.upsert(5, 1, at(1), 0);
  t.upsert(6, 1, at(1), 0);
  t.pick(1000, e, 2);
  t.sent();
  t.upsert(5, 2, at(1), 60000);
  t.on_overheard(5, 2, 61000, 0);
  t.upsert(5, 3, at(1), 121000);
  t.upsert(6, 3, at(1), 120000);
  TEST_ASSERT_EQUAL(1, t.pick(122000, e, 1));
  t.sent();
  TEST_ASSERT_EQUAL(6, e[0].src);
}

// Land says what it has of the last cycle, here two blocks of 30 s: that ends rows, and what it lacks is wanted again.
void test_land_says_what_it_has() {
  RelayTable t;
  RelayEntry e[6];
  t.upsert(5, 100, at(1), 0);
  t.upsert(6, 100, at(1), 1000);
  t.upsert(7, 100, at(1), 2000, 0, RELAY_MAX_COPIES);     // near land, only in case
  t.upsert(8, 101, at(1), 3000);
  t.upsert(9, 99, at(1), 500);
  t.pick(4000, e, 6);
  t.sent();
  t.on_overheard(6, 100, 5000, 4000);                     // 6 was carried twice and still didn't arrive
  uint8_t bits[HAVE_BYTES] = {};
  bits[0] = 1 << 5;
  bits[1] = 1 << 1;
  t.on_have(100, 2, bits);
  TEST_ASSERT_EQUAL(2, t.pending(6000));
  TEST_ASSERT_EQUAL(3, t.pick(6000, e, 6));
  t.sent();
  TEST_ASSERT_EQUAL(8, e[2].src);                         // not asked about: its second copy goes last
  TEST_ASSERT_TRUE(e[0].src + e[1].src == 13);
}

// It sent twice within one cycle. "Land has one of this cycle" may mean the first.
void test_second_location_of_a_cycle_is_not_taken_for_the_first() {
  RelayTable t;
  t.upsert(5, 100, at(1), 0);
  t.upsert(5, 101, at(1), 30000);
  t.upsert(6, 101, at(1), 30000);
  uint8_t bits[HAVE_BYTES] = {};
  bits[0] = 1 << 5 | 1 << 6;
  t.on_have(101, 2, bits);
  TEST_ASSERT_EQUAL(1, t.pending(31000));
}

void test_overheard_older_keeps_ours() {
  RelayTable t;
  t.upsert(5, 7, at(1), 0);
  t.on_overheard(5, 6, 1500, 0);
  TEST_ASSERT_EQUAL(1, t.size());
}

void test_carried_twice_then_done() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  RelayEntry e[1];
  TEST_ASSERT_EQUAL(1, t.pick(1000, e, 1));
  t.sent();
  TEST_ASSERT_EQUAL(0, t.pending(1000));
  TEST_ASSERT_EQUAL(1, t.pick(61000, e, 1));
  t.sent();
  TEST_ASSERT_EQUAL(0, t.pick(121000, e, 1));
  t.sent();
}

// The frame never got a free channel: its rows are still waiting.
void test_a_frame_that_never_went_out_carried_nothing() {
  RelayTable t;
  RelayEntry e[6];
  t.upsert(5, 1, at(1), 0);
  t.pick(1000, e, 6);
  t.pick(61000, e, 6);
  TEST_ASSERT_EQUAL(1, t.pending(62000));
  t.sent();
  TEST_ASSERT_EQUAL(0, t.pending(62000));
}

// Boat 5 sent as number 1 before it knew the time. The right number can look older than that.
void test_numbers_that_start_over_are_taken_after_a_while() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  t.upsert(5, 47762, at(2), 60000);
  TEST_ASSERT_EQUAL(1, t.size());
  RelayEntry e[1];
  t.pick(61000, e, 1);
  TEST_ASSERT_EQUAL(1, e[0].seq);
  t.upsert(5, 47770, at(3), 300000);
  t.pick(301000, e, 1);
  TEST_ASSERT_EQUAL(47770, e[0].seq);
}

void test_stale_rows_expire() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  TEST_ASSERT_EQUAL(1, t.pending(RELAY_ENTRY_MAX_AGE_MS));
  TEST_ASSERT_EQUAL(0, t.pending(RELAY_ENTRY_MAX_AGE_MS + 1));
}

void test_full_table_evicts_oldest() {
  RelayTable t;
  for (uint16_t s = 1; s <= NEARBY_CACHE_SIZE; ++s) t.upsert(s, 1, at(s), s);
  t.upsert(999, 1, at(9), 1000);
  TEST_ASSERT_EQUAL(NEARBY_CACHE_SIZE, t.size());
  RelayEntry e[NEARBY_CACHE_SIZE];
  TEST_ASSERT_EQUAL(NEARBY_CACHE_SIZE, t.pick(2000, e, NEARBY_CACHE_SIZE));
  t.sent();
  TEST_ASSERT_EQUAL(999, e[0].src);
  TEST_ASSERT_EQUAL(2, e[NEARBY_CACHE_SIZE - 1].src);   // src 1 (oldest) was evicted
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_newer_seq_replaces_older_ignored);
  RUN_TEST(test_pick_newest_first_and_caps);
  RUN_TEST(test_age_in_four_second_units);
  RUN_TEST(test_gateway_ack_and_newer_overheard_end_rows);
  RUN_TEST(test_overheard_once_leaves_a_second_copy_for_last);
  RUN_TEST(test_age_counts_from_when_it_was_made);
  RUN_TEST(test_boat_land_has_waited_for_goes_first);
  RUN_TEST(test_land_says_what_it_has);
  RUN_TEST(test_overheard_older_keeps_ours);
  RUN_TEST(test_second_location_of_a_cycle_is_not_taken_for_the_first);
  RUN_TEST(test_carried_twice_then_done);
  RUN_TEST(test_stale_rows_expire);
  RUN_TEST(test_a_frame_that_never_went_out_carried_nothing);
  RUN_TEST(test_numbers_that_start_over_are_taken_after_a_while);
  RUN_TEST(test_full_table_evicts_oldest);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

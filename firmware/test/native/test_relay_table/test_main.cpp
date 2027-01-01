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

void test_everyone_once_before_anyone_twice() {
  RelayTable t;
  for (uint16_t s = 1; s <= 8; ++s) t.upsert(s, 1, at(s), 1000 * s);
  RelayEntry e[6];
  uint8_t times[9] = {};
  TEST_ASSERT_EQUAL(6, t.pick(20000, e, 6));
  t.sent();
  for (const auto& x : e) times[x.src]++;
  TEST_ASSERT_EQUAL(2, t.pending(20000));
  TEST_ASSERT_EQUAL(6, t.pick(20000, e, 6));    // the remaining two, then second copies
  t.sent();
  TEST_ASSERT_EQUAL(0, times[e[0].src]);
  TEST_ASSERT_EQUAL(0, times[e[1].src]);
  TEST_ASSERT_EQUAL(1, times[e[2].src]);
}

// More wait than fit: two carriers that can't hear each other don't pick the same ones, nor does one of them
// always leave the same boats behind.
void test_carriers_share_out_what_does_not_fit() {
  RelayTable a, b;
  a.begin(40); b.begin(41);
  uint8_t by_a[21] = {}, both = 0;
  for (uint16_t seq = 1; seq <= 12; ++seq) {
    for (uint16_t s = 1; s <= 20; ++s) { a.upsert(s, seq, at(s), seq * 60000u); b.upsert(s, seq, at(s), seq * 60000u); }
    RelayEntry x[7], y[7];
    TEST_ASSERT_EQUAL(7, a.pick(seq * 60000u + 1000, x, 7));
    TEST_ASSERT_EQUAL(7, b.pick(seq * 60000u + 1000, y, 7));
    a.sent(); b.sent();
    for (const auto& p : x) { by_a[p.src]++; for (const auto& q : y) both += p.src == q.src; }
  }
  for (uint16_t s = 1; s <= 20; ++s) TEST_ASSERT_TRUE(by_a[s] >= 1);
  TEST_ASSERT_TRUE(both < 12 * 7 / 2);          // by chance it is a third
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
  t.on_overheard(6, 4);              // someone carried something newer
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
  t.on_overheard(5, 3);
  TEST_ASSERT_EQUAL(1, t.pending(2000));
  TEST_ASSERT_EQUAL(2, t.pick(2000, e, 6));
  t.sent();
  TEST_ASSERT_EQUAL(6, e[0].src);
  TEST_ASSERT_EQUAL(5, e[1].src);
  t.on_overheard(6, 3);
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

// What land said it lacks goes before what may still get there another way.
void test_what_land_lacks_goes_first() {
  RelayTable t;
  RelayEntry e[1];
  t.upsert(6, 100, at(1), 0);
  const uint8_t bits[HAVE_BYTES] = {};
  t.on_have(100, 1, bits);
  for (uint16_t s = 10; s < 30; ++s) t.upsert(s, 101, at(1), 30000);
  TEST_ASSERT_EQUAL(1, t.pick(32000, e, 1));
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
  t.on_overheard(6, 100);                     // 6 was carried twice and still didn't arrive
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

// Two Pis: what one has, the other may well lack. It is on land.
void test_what_one_pi_has_another_need_not() {
  RelayTable t;
  t.upsert(5, 100, at(1), 0);
  t.upsert(6, 100, at(1), 0);
  uint8_t has5[HAVE_BYTES] = {}, none[HAVE_BYTES] = {};
  has5[0] = 1 << 5;
  t.on_have(100, 1, has5, 0xFFF0);
  t.on_have(100, 1, none, 0xFFF1);
  TEST_ASSERT_EQUAL(1, t.pending(2000));                  // only 6 is wanted
  t.on_have(100, 1, none, 0xFFF0);                        // the Pi that set the bit takes it back
  TEST_ASSERT_EQUAL(2, t.pending(2000));
  t.on_gateway_ack(5, 100, 0xFFF1);
  t.on_have(100, 1, none, 0xFFF0);
  TEST_ASSERT_EQUAL(1, t.pending(2000));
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
  t.on_overheard(5, 6);
  TEST_ASSERT_EQUAL(1, t.size());
}

// A Pi without internet keeps what it has to itself. Near it boats say it once more, after what it lacks too.
void test_what_only_an_offline_pi_has_goes_out_once_more_and_last() {
  RelayTable t;
  RelayEntry e[6];
  uint8_t has[HAVE_BYTES] = {};
  has[0] = 1 << 5 | 1 << 6;
  t.upsert(5, 100, at(1), 0, 0, RELAY_MAX_COPIES);        // from a boat in range: only in case
  t.upsert(6, 100, at(1), 0);
  t.upsert(7, 100, at(1), 0);
  t.on_have(100, 1, has, 0xFFF1, true);
  TEST_ASSERT_EQUAL(1, t.pending(1000));
  TEST_ASSERT_EQUAL(3, t.pick(1000, e, 6));
  TEST_ASSERT_EQUAL(7, e[0].src);
  t.sent();
  t.on_have(100, 1, has, 0xFFF1, true);                   // it says so every 30 s: once is enough
  TEST_ASSERT_EQUAL(1, t.pick(31000, e, 6));
  TEST_ASSERT_EQUAL(7, e[0].src);
  t.sent();
  t.upsert(5, 101, at(1), 32000, 0, RELAY_MAX_COPIES);
  t.on_have(101, 1, has, 0xFFF0);                         // another Pi has it, and its internet works
  t.on_have(101, 1, has, 0xFFF1, true);
  TEST_ASSERT_EQUAL(1, t.pick(33000, e, 6));
  TEST_ASSERT_EQUAL(7, e[0].src);
}

// Of a newer one only the number was overheard: our old position must not go out under it, even if land lacks it.
void test_an_old_location_never_gets_a_new_number() {
  RelayTable t;
  RelayEntry e[6];
  const uint8_t none[HAVE_BYTES] = {};
  t.upsert(5, 100, at(1), 0);
  t.on_gateway_ack(5, 99, 0xFFF1);
  t.on_gateway_ack(5, 100, 0xFFF1);                       // that Pi has the old one: says nothing about the new one
  t.pick(1000, e, 6);
  t.on_overheard(5, 101);
  t.sent();
  t.on_have(101, 2, none);
  TEST_ASSERT_EQUAL(0, t.pick(31000, e, 6));
  t.upsert(5, 101, at(7), 32000, 8000);                   // now we have that one too
  TEST_ASSERT_EQUAL(0, t.pick(33000, e, 6));              // it is being carried
  t.on_have(101, 2, none);                                // but land lacks it
  TEST_ASSERT_EQUAL(1, t.pick(34000, e, 6));
  TEST_ASSERT_EQUAL(101, e[0].seq);
  TEST_ASSERT_EQUAL_INT32(7, e[0].lat1e7);
  TEST_ASSERT_EQUAL(2, e[0].age_4s);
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
  bool newest = false;
  for (const auto& x : e) { newest |= x.src == 999; TEST_ASSERT_TRUE(x.src != 1); }     // src 1 (oldest) was evicted
  TEST_ASSERT_TRUE(newest);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_newer_seq_replaces_older_ignored);
  RUN_TEST(test_everyone_once_before_anyone_twice);
  RUN_TEST(test_carriers_share_out_what_does_not_fit);
  RUN_TEST(test_age_in_four_second_units);
  RUN_TEST(test_gateway_ack_and_newer_overheard_end_rows);
  RUN_TEST(test_overheard_once_leaves_a_second_copy_for_last);
  RUN_TEST(test_age_counts_from_when_it_was_made);
  RUN_TEST(test_what_land_lacks_goes_first);
  RUN_TEST(test_land_says_what_it_has);
  RUN_TEST(test_what_one_pi_has_another_need_not);
  RUN_TEST(test_overheard_older_keeps_ours);
  RUN_TEST(test_an_old_location_never_gets_a_new_number);
  RUN_TEST(test_what_only_an_offline_pi_has_goes_out_once_more_and_last);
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

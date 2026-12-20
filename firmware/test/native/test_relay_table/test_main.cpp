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
  TEST_ASSERT_EQUAL(11, e[0].seq);
  TEST_ASSERT_EQUAL_INT32(3, e[0].lat1e7);
}

void test_pick_oldest_first_and_caps() {
  RelayTable t;
  for (uint16_t s = 1; s <= 8; ++s) t.upsert(s, 1, at(s), 1000 * (9 - s));   // src 8 heard first
  RelayEntry e[6];
  TEST_ASSERT_EQUAL(6, t.pick(20000, e, 6));
  TEST_ASSERT_EQUAL(8, e[0].src);
  TEST_ASSERT_EQUAL(3, e[5].src);
  TEST_ASSERT_EQUAL(2, t.pick(20000, e, 6));    // the remaining two
  TEST_ASSERT_EQUAL(0, t.pick(20000, e, 6));    // all carried, waiting for land
}

void test_age_in_four_second_units() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  RelayEntry e[1];
  t.pick(41000, e, 1);
  TEST_ASSERT_EQUAL(10, e[0].age_4s);
}

void test_gateway_ack_and_overheard_drop_rows() {
  RelayTable t;
  t.upsert(5, 3, at(1), 0);
  t.upsert(6, 3, at(1), 0);
  t.on_gateway_ack(5, 3);
  t.on_overheard(6, 4);              // someone carried something newer
  TEST_ASSERT_EQUAL(0, t.size());
}

void test_overheard_older_keeps_ours() {
  RelayTable t;
  t.upsert(5, 7, at(1), 0);
  t.on_overheard(5, 6);
  TEST_ASSERT_EQUAL(1, t.size());
}

void test_resend_after_no_ack_then_give_up() {
  RelayTable t;
  t.upsert(5, 1, at(1), 0);
  RelayEntry e[1];
  uint32_t now = 1000;
  for (int i = 0; i < RELAY_MAX_SENDS; ++i) {
    TEST_ASSERT_EQUAL(1, t.pick(now, e, 1));
    TEST_ASSERT_EQUAL(0, t.pick(now + 1000, e, 1));     // not yet
    now += RELAY_RESEND_AFTER_MS;
  }
  TEST_ASSERT_EQUAL(0, t.pick(now, e, 1));               // gave up
  TEST_ASSERT_EQUAL(0, t.size());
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
  RelayEntry e[6];
  t.pick(2000, e, 6);
  TEST_ASSERT_EQUAL(2, e[0].src);                       // src 1 (oldest) was evicted
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_newer_seq_replaces_older_ignored);
  RUN_TEST(test_pick_oldest_first_and_caps);
  RUN_TEST(test_age_in_four_second_units);
  RUN_TEST(test_gateway_ack_and_overheard_drop_rows);
  RUN_TEST(test_overheard_older_keeps_ours);
  RUN_TEST(test_resend_after_no_ack_then_give_up);
  RUN_TEST(test_stale_rows_expire);
  RUN_TEST(test_full_table_evicts_oldest);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

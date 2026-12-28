#include <unity.h>
#include "mesh/sos_state.h"

void test_idle_to_active() {
  SosState s;
  s.trigger(0, /*reason=*/0, /*user_id=*/42);
  TEST_ASSERT_EQUAL((int)SosPhase::ACTIVE, (int)s.phase());
  TEST_ASSERT_EQUAL(0u, s.next_retry_ms_from_now(0));   // first attempt immediate
}

void test_retry_schedule() {
  SosState s;
  s.trigger(0, 0, 1);
  s.note_tx(0);                                          // retry_idx -> 1 (12 s)
  TEST_ASSERT_EQUAL(12000u, s.next_retry_ms_from_now(0));
  s.note_tx(12000);                                      // retry_idx -> 2 (30 s)
  TEST_ASSERT_EQUAL(30000u, s.next_retry_ms_from_now(12000));
}

void test_acked_clears_to_acked() {
  SosState s;
  s.trigger(0, 0, 1);
  s.note_tx(0);
  s.on_ack(s.seq(), /*status=*/0);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.phase());
}

// A battery almost empty: the first calls as always, then only every 5 min, but never silence.
void test_low_battery_calls_less_often_but_goes_on() {
  SosState s;
  s.trigger(0, 0, 1);
  s.battery_check(8);
  s.note_tx(0);
  TEST_ASSERT_EQUAL(12000u, s.next_retry_ms_from_now(0));
  s.note_tx(12000);
  s.note_tx(42000);
  TEST_ASSERT_EQUAL((int)SosPhase::ACTIVE, (int)s.phase());
  TEST_ASSERT_EQUAL(300000u, s.next_retry_ms_from_now(42000));
}

void test_retries_across_the_millis_wrap() {
  SosState s;
  const uint32_t t = 0xFFFFFFFFu - 5000;
  s.trigger(t, 0, 1);
  s.note_tx(t);
  TEST_ASSERT_EQUAL(11000u, s.next_retry_ms_from_now(t + 1000));
  TEST_ASSERT_EQUAL(2000u, s.next_retry_ms_from_now(t + 10000));
}

void test_user_cancel_from_active() {
  SosState s;
  s.trigger(0, 0, 1);
  s.user_cancel();
  TEST_ASSERT_EQUAL((int)SosPhase::CANCELED, (int)s.phase());
}

void test_seq_persists_across_sessions() {
  SosState s;
  s.seed_from_nvs(42);
  s.trigger(0, 0, 1);
  TEST_ASSERT_EQUAL(43, s.seq());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_idle_to_active);
  RUN_TEST(test_retry_schedule);
  RUN_TEST(test_acked_clears_to_acked);
  RUN_TEST(test_low_battery_calls_less_often_but_goes_on);
  RUN_TEST(test_retries_across_the_millis_wrap);
  RUN_TEST(test_user_cancel_from_active);
  RUN_TEST(test_seq_persists_across_sessions);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

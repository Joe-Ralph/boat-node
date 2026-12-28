#include <unity.h>
#include "mesh/constants.h"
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
  s.heard_repeat();
  TEST_ASSERT_EQUAL(12000u, s.next_retry_ms_from_now(0));
  s.note_tx(12000);                                      // retry_idx -> 2 (30 s)
  s.heard_repeat();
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
  s.heard_repeat();
  TEST_ASSERT_EQUAL(12000u, s.next_retry_ms_from_now(0));
  s.note_tx(12000);
  s.heard_repeat();
  s.note_tx(42000);
  s.heard_repeat();
  TEST_ASSERT_EQUAL((int)SosPhase::ACTIVE, (int)s.phase());
  TEST_ASSERT_EQUAL(300000u, s.next_retry_ms_from_now(42000));
}

void test_retries_across_the_millis_wrap() {
  SosState s;
  const uint32_t t = 0xFFFFFFFFu - 5000;
  s.trigger(t, 0, 1);
  s.note_tx(t);
  s.heard_repeat();
  TEST_ASSERT_EQUAL(11000u, s.next_retry_ms_from_now(t + 1000));
  TEST_ASSERT_EQUAL(2000u, s.next_retry_ms_from_now(t + 10000));
}

// No boat passed it on: call again soon, for as long as it takes, and only then with longer and longer waits.
void test_calls_until_somebody_passes_it_on() {
  SosState s;
  s.trigger(0, 0, 1);
  uint32_t t = 0, longest = 0, last_new = 0;
  int sends = 0, news = 0;
  for (; t < 1800000; t += 100) {
    if (s.next_retry_ms_from_now(t)) continue;
    if (s.new_call(t)) { ++news; if (t - last_new > longest) longest = t - last_new; last_new = t; }
    s.note_tx(t);
    TEST_ASSERT_FALSE(s.new_call(t));
    ++sends;
    TEST_ASSERT_TRUE(s.next_retry_ms_from_now(t) <= (sends < SOS_UNHEARD_FAST ? SOS_UNHEARD_MS : SOS_UNHEARD_SLOW_MS));
  }
  TEST_ASSERT_TRUE(longest <= SOS_UNHEARD_NEW_MS);       // never the same frame for longer than that
  TEST_ASSERT_TRUE(news < 35 && sends > 100);
  while (s.next_retry_ms_from_now(t) || !s.new_call(t)) { if (!s.next_retry_ms_from_now(t)) s.note_tx(t); t += 100; }
  s.note_tx(t);
  s.heard_repeat();
  TEST_ASSERT_EQUAL(300000u, s.next_retry_ms_from_now(t));
  s.note_tx(t + 300000);                                 // the next call may go unheard again
  TEST_ASSERT_EQUAL(SOS_UNHEARD_SLOW_MS, s.next_retry_ms_from_now(t + 300000));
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
  RUN_TEST(test_calls_until_somebody_passes_it_on);
  RUN_TEST(test_user_cancel_from_active);
  RUN_TEST(test_seq_persists_across_sessions);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

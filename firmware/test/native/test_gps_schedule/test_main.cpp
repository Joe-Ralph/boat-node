// When the GPS receiver sleeps, and what happens with one that doesn't do as it is told.

#include <unity.h>
#include <initializer_list>
#include <string.h>
#include "node/gps_schedule.h"

namespace {

// A receiver, a boat that sends every `cycle` ms, and the glue between them, a turn every 5 ms.
struct Bench {
  GpsSchedule s;
  uint32_t t;
  uint32_t cycle = 60000, phase = 31000;
  bool sky = true, needed = false, deaf = false, sleepy = false, silent = false, clock_known = true;
  uint32_t to_fix = 2000;           // from waking to a position

  uint32_t gap_every = 0, gap = 0;  // now and then no position for a moment

  bool     off = false;
  uint32_t off_until = 0, on_since = 0;
  uint32_t on_ms = 0, sleeps = 0, wakes = 0, last_sleep = 0;
  uint32_t sends = 0, sends_with_fix = 0, last_fix = 0, longest_off = 0, off_since = 0;
  bool     any_fix = false;

  explicit Bench(uint32_t start = 0) : t(start), on_since(start) { s.begin(start); }

  uint32_t send_in() const { return clock_known ? cycle - (t - phase) % cycle : 0; }
  void wake() { off = false; on_since = t; if (t - off_since > longest_off) longest_off = t - off_since; }

  void step() {
    t += 5;
    if (off && (int32_t)(t - off_until) >= 0) wake();
    if (!off) on_ms += 5;
    if (!off && !silent && t % 1000 < 5 && t - on_since >= 500) {
      const bool fix = sky && t - on_since >= to_fix && !(gap_every && t % gap_every < gap);
      if (fix) { last_fix = t; any_fix = true; }
      s.heard(false, t);                                   // a sentence without a time in it
      s.heard(fix, t);
    }
    if ((t - phase) % cycle < 5) { ++sends; if (any_fix && t - last_fix < 5000) ++sends_with_fix; }
    switch (s.tick(needed, send_in(), t)) {
      case GpsSchedule::Do::NOTHING: break;
      case GpsSchedule::Do::WAKE: ++wakes; if (off && !sleepy) wake(); break;
      case GpsSchedule::Do::SLEEP:
        ++sleeps; last_sleep = s.sleep_ms();
        if (!deaf) { off = true; off_since = t; off_until = t + s.sleep_ms(); }
        break;
    }
  }
  void run(uint32_t ms) { for (uint32_t k = 0; k < ms; k += 5) step(); }
  void count_from_here() { on_ms = sleeps = wakes = sends = sends_with_fix = longest_off = 0; }
};

constexpr uint32_t MIN = 60000;

}  // namespace

void setUp() {}
void tearDown() {}

void test_awake_until_the_first_minutes_are_over() {
  Bench b;
  b.run(3 * MIN);
  TEST_ASSERT_EQUAL(0, b.sleeps);
  b.run(2 * MIN);
  TEST_ASSERT_TRUE(b.sleeps > 0);
}

void test_every_send_has_a_fresh_position() {
  for (uint32_t cycle : {30000u, 60000u, 120000u, 240000u}) {
    Bench b;
    b.cycle = cycle;
    b.run(5 * MIN);
    b.count_from_here();
    b.run(60 * MIN);
    TEST_ASSERT_EQUAL(60 * MIN / cycle, b.sends);
    TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
  }
}

void test_on_a_third_of_the_time() {
  Bench b;
  b.run(5 * MIN);
  b.count_from_here();
  b.run(60 * MIN);
  TEST_ASSERT_TRUE(b.on_ms > 60 * MIN / 3 && b.on_ms < 60 * MIN * 38 / 100);
  Bench small;                                             // a send every 30 s leaves it less rest
  small.cycle = 30000;
  small.run(5 * MIN);
  small.count_from_here();
  small.run(60 * MIN);
  TEST_ASSERT_TRUE(small.on_ms < 60 * MIN * 75 / 100);
}

void test_slow_to_find_the_satellites_still_in_time() {
  Bench b;
  b.to_fix = 19000;
  b.run(5 * MIN);
  b.count_from_here();
  b.run(30 * MIN);
  TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
}

void test_needed_wakes_at_once_and_keeps_it_awake() {
  Bench b;
  b.run(5 * MIN);
  while (!b.off) b.step();
  b.needed = true;
  b.step();
  TEST_ASSERT_FALSE(b.off);
  b.count_from_here();
  b.run(20 * MIN);
  TEST_ASSERT_EQUAL(0, b.sleeps);
  b.needed = false;
  b.run(2 * MIN);
  TEST_ASSERT_TRUE(b.sleeps > 0);
}

void test_longer_awake_every_half_hour() {
  Bench b;
  b.run(5 * MIN);
  uint32_t longest = 0, from = 0;
  bool was_off = true;
  for (uint32_t k = 0; k < 40 * MIN; k += 5) {
    b.step();
    if (was_off && !b.off) from = b.t;
    if (!was_off && b.off && b.t - from > longest) longest = b.t - from;
    was_off = b.off;
  }
  TEST_ASSERT_TRUE(longest >= GPS_REFRESH_MS);
}

void test_without_the_time_it_stays_awake() {
  Bench b;
  b.clock_known = false;
  b.run(20 * MIN);
  TEST_ASSERT_EQUAL(0, b.sleeps);
}

void test_never_a_position_ten_minutes_then_now_and_then() {
  Bench b;
  b.sky = false;
  b.run(GPS_FIRST_MS - 1000);
  TEST_ASSERT_EQUAL(0, b.sleeps);
  b.run(5 * MIN);
  b.count_from_here();
  b.run(60 * MIN);
  TEST_ASSERT_TRUE(b.on_ms < 60 * MIN * 85 / 100);
  b.sky = true;                                            // it finds it at the next try
  b.run(GPS_TRY_REST_MS + 5000);
  TEST_ASSERT_TRUE(b.any_fix);
}

// A roof for a minute or two is no reason for the long sleep of a boat without sky.
void test_a_short_loss_costs_only_that_time() {
  for (uint32_t k = 0; k < 30; ++k) {
    Bench b;
    b.cycle = 30000;
    b.run(5 * MIN + k * 1000);
    b.count_from_here();
    b.sky = false;
    b.run(100 * 1000);
    b.sky = true;
    b.run(40 * 1000);
    b.count_from_here();
    b.run(10 * MIN);
    TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
  }
}

// A cold receiver with a weak signal can take minutes for the first one.
void test_a_slow_first_position_after_a_start_under_a_roof() {
  Bench b;
  b.sky = false;
  b.to_fix = 5 * MIN;
  b.run(11 * MIN);
  b.sky = true;
  b.run(20 * MIN);
  TEST_ASSERT_TRUE(b.any_fix);
}

// It sleeps and wakes as told, but its position comes after our send.
void test_one_too_slow_for_our_send_stays_on() {
  for (uint32_t cycle : {30000u, 60000u, 120000u, 240000u})
    for (uint32_t slow : {22000u, 40000u, 80000u}) {
      Bench b;
      b.cycle = cycle;
      b.run(5 * MIN);
      b.to_fix = slow;
      b.run(60 * MIN);
      b.count_from_here();
      b.run(120 * MIN);
      TEST_ASSERT_TRUE(b.sends - b.sends_with_fix <= 4);       // it tries once an hour whether it still is that slow
      TEST_ASSERT_FALSE(b.s.always_on());
      b.to_fix = 2000;                                     // it was the weather
      b.run(65 * MIN);
      b.count_from_here();
      b.run(30 * MIN);
      TEST_ASSERT_TRUE(b.sleeps > 0);
      TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
    }
}

// Then a short gap must not put it to sleep.
void test_a_slow_one_with_gaps_stays_on() {
  Bench b;
  b.cycle = 240000;
  b.run(5 * MIN);
  b.to_fix = 40000;
  b.gap_every = 5 * MIN; b.gap = 5000;
  b.run(60 * MIN);
  b.count_from_here();
  b.run(120 * MIN);
  TEST_ASSERT_TRUE(b.sleeps <= 4);
}

// Every third time too slow.
void test_one_that_is_often_late_stays_on() {
  Bench b;
  b.run(5 * MIN);
  uint32_t n = 0;
  bool was_off = false;
  for (uint32_t k = 0; k < 180 * MIN; k += 5) {
    if (k == 60 * MIN) b.count_from_here();
    b.step();
    if (was_off && !b.off) b.to_fix = ++n % 3 ? 2000 : 25000;
    was_off = b.off;
  }
  TEST_ASSERT_TRUE(b.sends - b.sends_with_fix <= 4);
}

// Misses the call early in its sleep: silent until its own timer, and that is no reason to give it up.
void test_silent_until_its_own_timer_is_not_lost() {
  Bench b;
  b.cycle = 240000;
  b.run(5 * MIN);
  b.sleepy = true;
  while (!b.off) b.step();
  b.needed = true;
  b.run(5 * MIN);
  TEST_ASSERT_FALSE(b.s.lost());
  TEST_ASSERT_FALSE(b.off);
}

// Sleeps and never comes back, whatever we do.
void test_one_that_is_lost_is_remembered() {
  Bench b;
  b.run(5 * MIN);
  while (!b.off) b.step();
  b.silent = true;
  b.run(3 * MIN);
  TEST_ASSERT_TRUE(b.s.lost());
  Bench again;                                             // after its power was away
  again.s.begin(again.t, true);
  again.run(60 * MIN);
  TEST_ASSERT_EQUAL(0, again.sleeps);
}

void test_whose_time_counts_without_a_position() {
  Bench b;
  b.sky = false;
  b.run(9 * MIN);
  TEST_ASSERT_TRUE(b.s.untouched());                       // on since power-on: as good as it gets
  b.run(5 * MIN);
  TEST_ASSERT_FALSE(b.s.untouched());                      // it slept
  Bench c;
  c.run(10 * 1000);
  TEST_ASSERT_FALSE(c.s.untouched());                      // it has had a position: from now on only with one
}

void test_position_lost_and_found_again() {
  Bench b;
  b.run(10 * MIN);
  b.sky = false;
  b.run(60 * MIN);
  b.count_from_here();
  b.run(60 * MIN);
  TEST_ASSERT_TRUE(b.on_ms < 60 * MIN * 50 / 100);
  TEST_ASSERT_TRUE(b.longest_off <= GPS_TRY_REST_MS + 1000);
  b.sky = true;
  b.run(6 * MIN);
  b.count_from_here();
  b.run(20 * MIN);
  TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
}

// Copies of the NEO-6M don't all know the message.
void test_one_that_ignores_the_message_stays_on() {
  Bench b;
  b.deaf = true;
  b.run(15 * MIN);
  TEST_ASSERT_TRUE(b.s.always_on());
  TEST_ASSERT_FALSE(b.s.asleep());
  b.count_from_here();
  b.run(60 * MIN);
  TEST_ASSERT_EQUAL(0, b.sleeps);
  TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
}

void test_one_that_misses_the_call_wakes_by_its_own_timer_and_stays_on() {
  Bench b;
  b.sleepy = true;
  b.run(20 * MIN);
  TEST_ASSERT_TRUE(b.s.always_on());
  TEST_ASSERT_TRUE(b.longest_off <= 60000);
  TEST_ASSERT_EQUAL(b.sends, b.sends_with_fix);
  b.count_from_here();
  b.run(60 * MIN);
  TEST_ASSERT_EQUAL(0, b.sleeps);
}

void test_one_that_obeys_is_never_given_up() {
  Bench b;
  b.run(24 * 60 * MIN);
  TEST_ASSERT_FALSE(b.s.always_on());
}

// The chip restarted while the receiver slept.
void test_silent_at_the_start_is_called() {
  Bench b;
  b.off = true; b.off_until = b.t + 10 * MIN;
  b.run(GPS_QUIET_MS + 10);
  TEST_ASSERT_FALSE(b.off);
  Bench none;                                              // no receiver at all: a byte now and then does no harm
  none.silent = true;
  none.run(60 * MIN);
  TEST_ASSERT_TRUE(none.wakes <= 60 * MIN / GPS_QUIET_MS);
  TEST_ASSERT_EQUAL(0, none.sleeps);
}

void test_the_clock_may_run_over() {
  Bench b(0xFFFFFFFFu - 10 * MIN);
  b.run(5 * MIN);
  b.count_from_here();
  b.run(35 * MIN);
  TEST_ASSERT_TRUE(b.sends >= 34);
  TEST_ASSERT_TRUE(b.sends_with_fix + 1 >= b.sends);
  TEST_ASSERT_TRUE(b.on_ms < 35 * MIN / 2);
}

void test_the_message() {
  uint8_t m[GPS_SLEEP_LEN];
  TEST_ASSERT_EQUAL(16, gps_sleep_message(45000, m));
  // Header, class, id, length 8, 45000 ms = 0xAFC8, flags "backup"; then the checksum (8-bit Fletcher over class to payload).
  const uint8_t want[] = {0xB5, 0x62, 0x02, 0x41, 0x08, 0x00, 0xC8, 0xAF, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0xC4, 0x44};
  TEST_ASSERT_EQUAL_MEMORY(want, m, sizeof want);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_awake_until_the_first_minutes_are_over);
  RUN_TEST(test_every_send_has_a_fresh_position);
  RUN_TEST(test_on_a_third_of_the_time);
  RUN_TEST(test_slow_to_find_the_satellites_still_in_time);
  RUN_TEST(test_needed_wakes_at_once_and_keeps_it_awake);
  RUN_TEST(test_longer_awake_every_half_hour);
  RUN_TEST(test_without_the_time_it_stays_awake);
  RUN_TEST(test_never_a_position_ten_minutes_then_now_and_then);
  RUN_TEST(test_position_lost_and_found_again);
  RUN_TEST(test_a_short_loss_costs_only_that_time);
  RUN_TEST(test_a_slow_first_position_after_a_start_under_a_roof);
  RUN_TEST(test_one_too_slow_for_our_send_stays_on);
  RUN_TEST(test_a_slow_one_with_gaps_stays_on);
  RUN_TEST(test_one_that_is_often_late_stays_on);
  RUN_TEST(test_silent_until_its_own_timer_is_not_lost);
  RUN_TEST(test_one_that_is_lost_is_remembered);
  RUN_TEST(test_whose_time_counts_without_a_position);
  RUN_TEST(test_one_that_ignores_the_message_stays_on);
  RUN_TEST(test_one_that_misses_the_call_wakes_by_its_own_timer_and_stays_on);
  RUN_TEST(test_one_that_obeys_is_never_given_up);
  RUN_TEST(test_silent_at_the_start_is_called);
  RUN_TEST(test_the_clock_may_run_over);
  RUN_TEST(test_the_message);
  return UNITY_END();
}

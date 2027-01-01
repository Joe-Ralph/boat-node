// The status light: what each code looks like, and when a boat shows which.
// The codes and the reasons for them: docs/boatnode-light.md.

#include <unity.h>
#include <string.h>
#include <vector>
#include "node/boat_node.h"
#include "node/status_light.h"

namespace {

constexpr LightCode ALL[] = {LightCode::TRACKED, LightCode::PASSED_ON, LightCode::NOT_TRACKED,
                             LightCode::SOS_CALLING, LightCode::SOS_ANSWERED, LightCode::PHONE};
bool calm(LightCode c) { return c == LightCode::TRACKED || c == LightCode::PASSED_ON || c == LightCode::NOT_TRACKED; }
bool lit(const Rgb& c) { return c.r || c.g || c.b; }

struct Seen { uint32_t at, on; Rgb colour; };

// Watches the light for a while, a look every `step` ms, and lists the flashes that ended.
std::vector<Seen> watch(StatusLight& l, LightCode c, bool low, uint32_t from, uint32_t ms, uint32_t step = 1) {
  std::vector<Seen> v;
  Rgb now;
  uint32_t since = from;
  for (uint32_t k = 0; k < ms; k += step) {
    const uint32_t t = from + k;
    const Rgb x = l.show(c, low, t);
    if (x == now) continue;
    if (lit(now)) v.push_back({since, t - since, now});
    now = x; since = t;
  }
  return v;
}

float average_ma(LightCode c, bool low) {        // 12 mA for a colour at full, without the 0.6 mA the part always takes
  const LightPattern& p = light_pattern(c);
  auto ma = [](const Flash& f) { return (f.colour.r + f.colour.g + f.colour.b) / 255.0f * 12 * f.on_ms; };
  float sum = 0;
  for (uint8_t i = 0; i < p.n; ++i) sum += ma(p.flash[i]);
  if (low) sum += ma(LOW_BATTERY_FLASH);
  return sum / p.period_ms;
}

constexpr uint16_t PI_A = 0xFFF0;
constexpr uint32_t T0 = 1766220000;

// One boat, and a Pi that we play by hand.
struct Bench {
  BoatNode b;
  uint32_t t = 0;
  uint16_t last_seq = 0;
  bool     answered = false;             // the Pi lists what it hears
  uint8_t  land_flags = 0;
  int      sent = 0;
  explicit Bench(uint16_t src = 7, bool registered = true) {
    BoatConfig c; c.src = src; memcpy(c.key, "BoatNodeBenchKey", 16); c.registered = registered;
    b.begin(c, 0);
    b.set_fix(true, 95000000, 792000000, 0, 0);
    b.set_battery(80);
  }
  void beacon(bool list) {
    Header h; h.type = PKT_BEACON; h.src = PI_A; h.ts = T0 + t / 1000; h.ttl = 1; h.flags = cycle_flags(1) | land_flags;
    const AckRef me{b.src(), last_seq};
    uint8_t f[MAX_FRAME_LEN];
    b.on_rx(f, encode_beacon(h, &me, list ? 1 : 0, nullptr, 0, f), 5.0f, t);
  }
  void map(uint16_t bit) {
    Header h; h.type = PKT_HAVE; h.src = PI_A; h.ts = T0 + t / 1000; h.ttl = 1; h.flags = cycle_flags(1) | land_flags;
    h.seq = (uint16_t)(h.ts / 30 - 1);
    uint8_t have[HAVE_BYTES] = {}, f[MAX_FRAME_LEN];
    have[bit / 8] |= 1 << (bit % 8);
    b.on_rx(f, encode_have(h, have, f), 5.0f, t);
  }
  void run_s(uint32_t s) {
    uint8_t f[MAX_FRAME_LEN];
    for (const uint32_t end = t + s * 1000; t < end; t += 10) {
      if (t % 1000 == 0) b.set_unix_time(T0 + t / 1000, t);
      if (t % 30000 == 600) beacon(answered && last_seq);
      b.tick(t);
      if (const size_t n = b.peek_tx(f, t)) {
        Frame x;
        if (decode(f, n, &x) == DecOk && (x.hdr.type == PKT_POS || x.hdr.type == PKT_PACK)) { last_seq = x.hdr.seq; ++sent; }
        b.tx_done();
      }
    }
  }
  int light() const { return (int)b.light(t); }
  void land_answers_sos() {
    Header h; h.type = PKT_ACK; h.src = PI_A; h.seq = 1; h.ts = T0 + t / 1000; h.ttl = 4;
    uint8_t f[MAX_FRAME_LEN];
    b.on_rx(f, encode_ack((const uint8_t*)"BoatNodeBenchKey", h, b.src(), b.sos_seq(), SOS_RECEIVED, f), 5.0f, t);
  }
};

}  // namespace

#define IS(code, bench) TEST_ASSERT_EQUAL((int)LightCode::code, (bench).light())

// ---- the look of each code -------------------------------------------------

// The table in the guide, as the light really shows it.
void test_each_code_looks_as_the_guide_says() {
  const struct { LightCode c; uint32_t period, flashes, on; char colour; } GUIDE[] = {
    {LightCode::TRACKED, 4000, 1, 40, 'g'}, {LightCode::PASSED_ON, 4000, 2, 40, 'b'}, {LightCode::NOT_TRACKED, 4000, 3, 40, 'o'},
    {LightCode::SOS_CALLING, 250, 1, 50, 'r'}, {LightCode::SOS_ANSWERED, 2000, 1, 1800, 'g'}, {LightCode::PHONE, 200, 1, 60, 'w'},
  };
  for (const auto& g : GUIDE) {
    StatusLight l;
    if (g.c == LightCode::PHONE) l.phone(1000);
    const uint32_t rounds = g.c == LightCode::PHONE ? 20 : 5;
    const auto v = watch(l, g.c == LightCode::PHONE ? LightCode::TRACKED : g.c, false, 1000, LIGHT_PAUSE_MS + rounds * g.period);
    TEST_ASSERT_EQUAL(rounds * g.flashes, v.size() - (g.c == LightCode::SOS_CALLING ? LIGHT_PAUSE_MS / g.period : 0));     // an SOS starts without the pause
    for (const auto& f : v) {
      TEST_ASSERT_EQUAL(g.on, f.on);
      const Rgb& c = f.colour;
      const char is = c.r && c.g && c.b ? 'w' : c.r && c.g ? 'o' : c.r ? 'r' : c.g ? 'g' : 'b';
      TEST_ASSERT_EQUAL(g.colour, is);
    }
  }
}

// Someone who can't tell red from green, or sees no colour at all in the sun, still has the rhythm.
void test_no_two_codes_share_a_rhythm() {
  for (LightCode a : ALL)
    for (LightCode b : ALL) {
      if (a == b) continue;
      const LightPattern &x = light_pattern(a), &y = light_pattern(b);
      const bool same = x.n == y.n && x.period_ms == y.period_ms;
      TEST_ASSERT_FALSE(same);
    }
}

void test_low_battery_is_a_long_red_after_a_calm_code() {
  for (LightCode c : ALL) {
    if (c == LightCode::PHONE) continue;
    StatusLight plain, low;
    const auto a = watch(plain, c, false, 0, LIGHT_PAUSE_MS + 4 * 4000), b = watch(low, c, true, 0, LIGHT_PAUSE_MS + 4 * 4000);
    int reds = 0;
    for (const auto& f : b) if (f.on == LOW_BATTERY_FLASH.on_ms && f.colour == LOW_BATTERY_FLASH.colour) ++reds;
    TEST_ASSERT_EQUAL(calm(c) ? 4 : 0, reds);                  // an SOS shows nothing but the SOS
    TEST_ASSERT_EQUAL(a.size() + reds, b.size());              // and the code itself stays whole
  }
  // Far enough from the code's own flashes to be seen apart from them.
  for (LightCode c : ALL) if (calm(c)) {
    const LightPattern& p = light_pattern(c);
    const Flash& last = p.flash[p.n - 1];
    TEST_ASSERT_TRUE(LOW_BATTERY_FLASH.at_ms - (last.at_ms + last.on_ms) >= 1000);
    TEST_ASSERT_TRUE(p.period_ms - (LOW_BATTERY_FLASH.at_ms + LOW_BATTERY_FLASH.on_ms) >= 1000);
  }
}

void test_what_the_codes_cost() {
  TEST_ASSERT_TRUE(average_ma(LightCode::TRACKED, false) < 0.15f);
  TEST_ASSERT_TRUE(average_ma(LightCode::PASSED_ON, false) < 0.30f);
  TEST_ASSERT_TRUE(average_ma(LightCode::NOT_TRACKED, false) < 0.45f);
  TEST_ASSERT_TRUE(average_ma(LightCode::NOT_TRACKED, true) < 0.75f);
  TEST_ASSERT_TRUE(average_ma(LightCode::SOS_CALLING, false) < 2.5f);
}

// ---- changes ---------------------------------------------------------------

// From any code to any other: dark for a moment, then the new one from its first flash. An SOS doesn't wait.
void test_every_change_starts_a_whole_round() {
  for (LightCode from : ALL) for (LightCode to : ALL) for (uint32_t at = 700; at < 4700; at += 97) {
    if (from == to || from == LightCode::PHONE || to == LightCode::PHONE) continue;
    StatusLight l;
    watch(l, from, at % 2, 0, at);
    uint32_t first = 0;
    while (first < 3000 && !lit(l.show(to, false, at + first))) ++first;
    if (to == LightCode::SOS_CALLING) TEST_ASSERT_EQUAL(0, first); else TEST_ASSERT_EQUAL(LIGHT_PAUSE_MS, first);
    const LightPattern& p = light_pattern(to);
    TEST_ASSERT_EQUAL(p.n * 2, watch(l, to, false, at + first, 2 * p.period_ms).size());
  }
}

void test_a_phone_shows_for_five_seconds_but_never_over_an_sos() {
  StatusLight l;
  l.show(LightCode::TRACKED, false, 0);
  l.phone(1000);
  uint32_t white = 0, last = 0;
  for (uint32_t t = 1000; t < 12000; ++t) {
    const Rgb c = l.show(LightCode::TRACKED, false, t);
    if (c.r && c.g && c.b) { ++white; last = t; }
  }
  TEST_ASSERT_TRUE(white > 1000 && last < 1000 + PHONE_LIGHT_MS);
  for (LightCode c : {LightCode::SOS_CALLING, LightCode::SOS_ANSWERED}) {
    l.phone(20000);
    for (uint32_t t = 20000; t < 26000; ++t) { const Rgb x = l.show(c, false, t); TEST_ASSERT_FALSE(x.r && x.g && x.b); }
  }
}

// A chip that sleeps until next_change_in() shows the same as one that never does.
void test_a_sleeping_chip_shows_the_same() {
  for (LightCode c : ALL) for (int low = 0; low < 2; ++low) {
    StatusLight awake, asleep;
    if (c == LightCode::PHONE) { awake.phone(0); asleep.phone(0); }
    const LightCode ask = c == LightCode::PHONE ? LightCode::PASSED_ON : c;
    uint32_t wake = 0, wakes = 0;
    Rgb held;
    for (uint32_t t = 0; t < 20000; ++t) {
      const Rgb a = awake.show(ask, low, t);
      if (t == wake) { held = asleep.show(ask, low, t); wake = t + asleep.next_change_in(t); ++wakes; TEST_ASSERT_TRUE(wake > t); }
      if (c != LightCode::PHONE || t < PHONE_LIGHT_MS) TEST_ASSERT_TRUE(a == held);    // the end of the phone's 5 s is seen a flash late
    }
    if (calm(c)) TEST_ASSERT_TRUE(wakes <= 5 * 8 + 3);                                 // and it wakes only for the changes
  }
}

// It also wakes for other things, at any moment.
void test_waking_in_between_changes_nothing() {
  StatusLight awake, now_and_then;
  uint32_t next = 0, rnd = 99;
  Rgb held;
  for (uint32_t t = 0; t < 60000; ++t) {
    const Rgb a = awake.show(LightCode::NOT_TRACKED, true, t);
    if (t >= next) {
      held = now_and_then.show(LightCode::NOT_TRACKED, true, t);
      rnd = rnd * 1103515245 + 12345;
      const uint32_t change = now_and_then.next_change_in(t), other = 1 + rnd / 65536 % 700;
      next = t + (change < other ? change : other);
    }
    TEST_ASSERT_TRUE(a == held);
  }
}

// A send blocks the program for up to 0.6 s. No flash gets longer by it, and the count is never cut short.
void test_a_send_does_not_spoil_the_count() {
  for (int announced = 0; announced < 2; ++announced)
    for (uint32_t at = 5000; at < 9000; at += 7) {
      StatusLight l;
      Rgb now;
      uint32_t since = 0;
      std::vector<Seen> after;
      for (uint32_t t = 0; t < 14000; ++t) {
        if (t >= at && t < at + 430) {
          if (announced && t == at) { l.pause(); if (lit(now)) TEST_ASSERT_TRUE(t - since <= 40); now = Rgb{}; since = t; }
          continue;
        }
        const Rgb x = l.show(LightCode::NOT_TRACKED, false, t);
        if (x == now) continue;
        if (lit(now) && t > at + 430 && since >= at + 430) after.push_back({since, t - since, now});
        now = x; since = t;
      }
      // The light goes dark for a moment, then come whole rounds of three.
      TEST_ASSERT_TRUE(after.size() >= 3);
      const uint32_t slack = announced ? 0 : LIGHT_LATE_MS;             // one that wasn't announced can cut a flash a little short
      TEST_ASSERT_TRUE(after[1].at - after[0].at >= 300 - slack && after[1].at - after[0].at <= 300);
      TEST_ASSERT_EQUAL(300, after[2].at - after[1].at);
      if (announced) TEST_ASSERT_TRUE(after[0].at >= at + 430 + LIGHT_PAUSE_MS);
      for (const auto& f : after) TEST_ASSERT_TRUE(f.on <= 40 && f.on >= 40 - slack);
    }
}

void test_the_clock_may_wrap() {
  StatusLight a, b;
  const uint32_t base = 0xFFFFFFFFu - 9000;
  for (uint32_t t = 0; t < 20000; ++t)
    TEST_ASSERT_TRUE(a.show(LightCode::PASSED_ON, true, t) == b.show(LightCode::PASSED_ON, true, base + t));
}

// ---- which code when -------------------------------------------------------

void test_tracked_needs_lands_word() {
  Bench x;
  x.b.set_journey(true);
  x.run_s(300);
  TEST_ASSERT_TRUE(x.sent >= 5);
  IS(NOT_TRACKED, x);                              // land is heard, but hasn't said that it has us
  x.answered = true;
  x.run_s(60);
  IS(TRACKED, x);
}

void test_tracked_ends_when_land_stops_saying_so() {
  Bench x;
  x.b.set_journey(true);
  x.answered = true;
  x.run_s(300);
  IS(TRACKED, x);
  x.answered = false;
  x.run_s(4 * 60);
  IS(TRACKED, x);                                  // some positions may get lost
  x.run_s(90);
  IS(NOT_TRACKED, x);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)x.b.link(x.t));     // which the old green went by
}

// In range, but nothing that says where the person is goes out.
void test_no_journey_is_not_tracked() {
  Bench x;
  x.answered = true;
  x.run_s(600);
  TEST_ASSERT_TRUE(x.b.link(x.t) == LinkPhase::IN_RANGE || x.sent == 0);
  IS(NOT_TRACKED, x);
  x.b.set_journey(true);
  x.run_s(120);
  IS(TRACKED, x);
  x.b.set_journey(false);
  IS(NOT_TRACKED, x);                              // at once
  x.run_s(120);
  IS(NOT_TRACKED, x);
  x.b.set_journey(true);
  IS(NOT_TRACKED, x);                              // what land had is from before
}

void test_no_gps_fix_is_not_tracked() {
  Bench x;
  x.b.set_fix(false, 0, 0, 0, 0);
  x.b.set_journey(true);
  x.answered = true;
  x.run_s(300);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)x.b.link(x.t));
  IS(NOT_TRACKED, x);
  x.b.set_fix(true, 95000000, 792000000, 0, 0);
  x.run_s(90);
  IS(TRACKED, x);
  x.b.set_fix(false, 0, 0, 0, 0);                  // the old position still goes out
  x.run_s(6 * 60);
  IS(NOT_TRACKED, x);
}

void test_a_board_land_does_not_know_is_not_tracked() {
  Bench x(7, /*registered=*/false);
  x.b.set_journey(true);
  x.answered = true;
  x.run_s(300);
  IS(NOT_TRACKED, x);
}

void test_a_pi_without_internet_does_not_count() {
  Bench x;
  x.b.set_journey(true);
  x.answered = true;
  x.land_flags = FLAG_LAND_OFFLINE;
  x.run_s(300);
  x.map(7);
  IS(NOT_TRACKED, x);
  x.land_flags = 0;
  x.run_s(60);
  IS(TRACKED, x);
}

// Land's map counts too, but only where the bit can be nobody else's.
void test_lands_map() {
  Bench x, far(7 + HAVE_BITS);
  for (Bench* b : {&x, &far}) { b->b.set_journey(true); b->run_s(300); }
  x.map(8);
  IS(NOT_TRACKED, x);
  for (Bench* b : {&x, &far}) for (int i = 0; i < 40 && b->light() != (int)LightCode::TRACKED; ++i) { b->run_s(1); b->map(7); }
  IS(TRACKED, x);
  IS(NOT_TRACKED, far);
}

// With 232 boats or more, two can share a bit. Once such an id is about, only land naming us counts.
void test_lands_map_in_a_fleet_with_high_ids() {
  Bench x;
  x.b.set_journey(true);
  x.run_s(300);
  Header h; h.type = PKT_POS; h.src = 7 + HAVE_BITS; h.seq = 1; h.flags = FLAG_JOURNEY | cycle_flags(1);
  uint8_t f[MAX_FRAME_LEN];
  x.b.on_rx(f, encode_pos(h, Location{}, f), 5.0f, x.t);
  for (int i = 0; i < 40; ++i) { x.run_s(1); x.map(7); IS(NOT_TRACKED, x); }
  x.answered = true;
  x.run_s(60);
  IS(TRACKED, x);
}

// Where each boat sends every 2 minutes, one or two lost positions are no reason for an alarm.
void test_big_fleets_get_ten_minutes() {
  for (uint8_t code : {(uint8_t)3, (uint8_t)4}) {
    BoatNode b;
    BoatConfig c; c.src = 7;
    b.begin(c, 0);
    b.set_journey(true);
    b.set_fix(true, 95000000, 792000000, 0, 0);
    uint8_t f[MAX_FRAME_LEN];
    uint32_t green_until = 0;
    for (uint32_t t = 0; t < 40 * 60000; t += 10) {
      if (t % 1000 == 0) b.set_unix_time(T0 + t / 1000, t);
      Header h; h.type = PKT_BEACON; h.src = PI_A; h.ts = T0 + t / 1000; h.ttl = 1; h.flags = cycle_flags(code);
      if (t % 30000 == 600) b.on_rx(f, encode_beacon(h, nullptr, 0, nullptr, 0, f), 5.0f, t);
      b.tick(t);
      if (const size_t n = b.peek_tx(f, t)) {
        Frame x;
        if (t < 15 * 60000 && decode(f, n, &x) == DecOk && x.hdr.type == PKT_POS) {
          const AckRef me{7, x.hdr.seq};
          b.on_rx(f, encode_beacon(h, &me, 1, nullptr, 0, f), 5.0f, t);
        }
        b.tx_done();
      }
      if (b.light(t) == LightCode::TRACKED) green_until = t;
    }
    const uint32_t kept = green_until - 15 * 60000;
    TEST_ASSERT_TRUE(code == 3 ? kept <= PROOF_MAX_AGE_MS : kept > PROOF_MAX_AGE_MS && kept <= PROOF_MAX_AGE_BIG_MS);
  }
}

void test_sos_comes_first_and_its_answer_stays_an_hour() {
  Bench x;
  x.b.set_journey(true);
  x.answered = true;
  x.run_s(300);
  x.b.trigger_sos(0, 0, x.t);
  IS(SOS_CALLING, x);
  x.run_s(20);
  IS(SOS_CALLING, x);
  x.land_answers_sos();
  IS(SOS_ANSWERED, x);
  x.run_s(10 * 60);
  TEST_ASSERT_EQUAL((int)SosPhase::IDLE, (int)x.b.sos_phase());        // the call itself is over after 5 min
  IS(SOS_ANSWERED, x);
  x.run_s(51 * 60);
  IS(TRACKED, x);
  x.b.trigger_sos(0, 0, x.t);                                          // called again, and a false alarm this time
  IS(SOS_CALLING, x);
  x.b.cancel_sos(x.t);
  IS(TRACKED, x);
}

void test_a_new_sos_ends_the_old_answer() {
  Bench x;
  x.b.trigger_sos(0, 0, x.t);
  x.run_s(1);
  x.land_answers_sos();
  x.run_s(400);
  IS(SOS_ANSWERED, x);
  x.b.trigger_sos(0, 0, x.t);
  IS(SOS_CALLING, x);
  x.run_s(5);
  x.b.cancel_sos(x.t);
  x.run_s(5);
  IS(NOT_TRACKED, x);
}

// The reading dips while the radio sends. And the v1 board has no reading at all.
void test_low_battery_does_not_flicker() {
  Bench x;
  TEST_ASSERT_FALSE(x.b.battery_low());
  x.b.set_battery(20); TEST_ASSERT_FALSE(x.b.battery_low());
  x.b.set_battery(19); TEST_ASSERT_TRUE(x.b.battery_low());
  x.b.set_battery(23); TEST_ASSERT_TRUE(x.b.battery_low());
  x.b.set_battery(25); TEST_ASSERT_FALSE(x.b.battery_low());
  x.b.set_battery(5);  TEST_ASSERT_TRUE(x.b.battery_low());
  x.b.set_battery(BATT_UNKNOWN); TEST_ASSERT_FALSE(x.b.battery_low());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_each_code_looks_as_the_guide_says);
  RUN_TEST(test_no_two_codes_share_a_rhythm);
  RUN_TEST(test_low_battery_is_a_long_red_after_a_calm_code);
  RUN_TEST(test_what_the_codes_cost);
  RUN_TEST(test_every_change_starts_a_whole_round);
  RUN_TEST(test_a_phone_shows_for_five_seconds_but_never_over_an_sos);
  RUN_TEST(test_a_sleeping_chip_shows_the_same);
  RUN_TEST(test_waking_in_between_changes_nothing);
  RUN_TEST(test_a_send_does_not_spoil_the_count);
  RUN_TEST(test_the_clock_may_wrap);
  RUN_TEST(test_tracked_needs_lands_word);
  RUN_TEST(test_tracked_ends_when_land_stops_saying_so);
  RUN_TEST(test_no_journey_is_not_tracked);
  RUN_TEST(test_no_gps_fix_is_not_tracked);
  RUN_TEST(test_a_board_land_does_not_know_is_not_tracked);
  RUN_TEST(test_a_pi_without_internet_does_not_count);
  RUN_TEST(test_lands_map);
  RUN_TEST(test_lands_map_in_a_fleet_with_high_ids);
  RUN_TEST(test_big_fleets_get_ten_minutes);
  RUN_TEST(test_sos_comes_first_and_its_answer_stays_an_hour);
  RUN_TEST(test_a_new_sos_ends_the_old_answer);
  RUN_TEST(test_low_battery_does_not_flicker);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

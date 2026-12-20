// Fleet simulation: several BoatNodes and one GatewayNode share one simulated
// channel. `link[a][b]` says whether b hears a. Time runs in 50 ms steps.
// This exercises the whole scheme end to end without radios.

#include <unity.h>
#include <string.h>
#include <set>
#include <utility>
#include "node/boat_node.h"
#include "node/gateway_node.h"

namespace {

constexpr int MAXN = 8;            // boats; gateway is index MAXN
constexpr int GW = MAXN;
constexpr uint16_t GW_SRC = 0xFFF0;

struct Sim {
  BoatNode    boats[MAXN];
  int         n = 0;
  GatewayNode gw;
  bool        link[MAXN + 1][MAXN + 1] = {};
  uint32_t    t = 0;
  std::set<std::pair<uint16_t, uint16_t>> land_loc;   // (src, seq) of locations land got
  std::set<uint16_t> land_srcs;                       // boats land has a location for
  std::set<uint16_t> land_srcs_with_position;
  int land_sos = 0, land_cancel = 0;
  uint32_t airtime_frames = 0;

  static uint16_t src_of(int i) { return (uint16_t)(100 + i); }
  static void key_of(uint16_t src, uint8_t k[16]) { for (int i = 0; i < 16; ++i) k[i] = (uint8_t)(src * 7 + i); }

  static bool lookup(uint16_t src, uint8_t k[16], void*) {
    if (src < 100 || src >= 100 + MAXN) return false;
    key_of(src, k);
    return true;
  }
  static void sink(const Frame& f, const uint8_t*, size_t, float, void* ctx) {
    Sim* s = static_cast<Sim*>(ctx);
    if (f.hdr.type == PKT_POS || f.hdr.type == PKT_RELAY) {
      s->land_loc.insert({f.hdr.src, f.hdr.seq});
      s->land_srcs.insert(f.hdr.src);
      if (f.hdr.flags & FLAG_JOURNEY) s->land_srcs_with_position.insert(f.hdr.src);
      for (uint8_t i = 0; i < f.n_entries; ++i) {
        s->land_loc.insert({f.entries[i].src, f.entries[i].seq});
        s->land_srcs.insert(f.entries[i].src);
        s->land_srcs_with_position.insert(f.entries[i].src);
      }
    }
    if (f.hdr.type == PKT_SOS) s->land_sos++;
    if (f.hdr.type == PKT_CANCEL) s->land_cancel++;
  }

  void setup(int boats, bool journey = true) {
    n = boats;
    for (int i = 0; i < n; ++i) {
      BoatConfig c; c.src = src_of(i); key_of(c.src, c.key);
      boats_begin(i, c);
      this->boats[i].set_journey(journey);
      this->boats[i].set_fix(true, 95000000 + i * 1000, 792000000, 200, 9000);
      this->boats[i].set_battery(80);
    }
    gw.begin(GW_SRC, &Sim::lookup, &Sim::sink, this, 0);
    gw.set_unix_time(1766220000, 0);
  }
  void boats_begin(int i, const BoatConfig& c) { boats[i].begin(c, t + i * 37); }

  void both(int a, int b, bool on) { link[a][b] = on; link[b][a] = on; }

  void deliver(int from, const uint8_t* buf, size_t len) {
    airtime_frames++;
    for (int to = 0; to < n; ++to)
      if (to != from && link[from][to]) boats[to].on_rx(buf, len, 0.0f, t);
    if (from != GW && link[from][GW]) gw.on_rx(buf, len, 0.0f, t);
  }

  void step() {
    uint8_t buf[MAX_FRAME_LEN];
    for (int i = 0; i < n; ++i) {
      boats[i].tick(t);
      size_t len = boats[i].peek_tx(buf);
      if (len) { boats[i].tx_done(); deliver(i, buf, len); }
    }
    gw.tick(t);
    size_t len = gw.peek_tx(buf);
    if (len) { gw.tx_done(); deliver(GW, buf, len); }
    t += 50;
  }
  void run_s(uint32_t seconds) { const uint32_t end = t + seconds * 1000; while (t < end) step(); }
};

Sim* sim = nullptr;

}  // namespace

void setUp()    { sim = new Sim(); }
void tearDown() { delete sim; sim = nullptr; }

// A in range; B and C out of range but hear A. The scheme Joe described.
void test_out_of_range_boats_reach_land_through_in_range_boat() {
  Sim& s = *sim;
  s.setup(3);
  s.both(0, GW, true);
  s.both(1, 0, true);
  s.both(2, 0, true);
  s.run_s(10 * 60);

  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED,  (int)s.boats[1].link(s.t));
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED,  (int)s.boats[2].link(s.t));
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(1)));
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(2)));
  TEST_ASSERT_TRUE(s.boats[0].stats().relayed_entries >= 6);
  TEST_ASSERT_EQUAL((int)LedPattern::RELAYED, (int)s.boats[1].led(s.t));
  // Land acked what A carried, so A's table doesn't grow.
  TEST_ASSERT_TRUE(s.boats[0].relay_backlog() <= 2);
}

// Boat sails out: in range -> out within 3 missed beacons (95 s) -> relayed by a neighbour.
void test_boat_sailing_out_switches_to_mesh() {
  Sim& s = *sim;
  s.setup(2);
  s.both(0, GW, true);
  s.both(1, GW, true);
  s.both(0, 1, true);
  s.run_s(5 * 60);
  TEST_ASSERT_TRUE(s.boats[1].link(s.t) == LinkPhase::IN_RANGE);

  s.both(1, GW, false);                       // boat 1 sails past the gateway's range
  const uint32_t left = s.t;
  while (s.boats[1].link(s.t) == LinkPhase::IN_RANGE && s.t - left < 200000) s.step();
  TEST_ASSERT_TRUE(s.t - left <= BEACON_TIMEOUT_MS + 100);

  s.run_s(5 * 60);
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED, (int)s.boats[1].link(s.t));
  const size_t before = s.land_loc.size();
  s.run_s(5 * 60);
  TEST_ASSERT_TRUE(s.land_loc.size() > before);   // still reaching land, through boat 0
}

// Hears land but land can't hear it: must NOT think it's in range.
void test_one_way_link_is_not_in_range() {
  Sim& s = *sim;
  s.setup(2);
  s.both(0, GW, true);
  s.link[GW][1] = true;                       // boat 1 hears land
  s.link[1][GW] = false;                      // land does not hear boat 1
  s.both(0, 1, true);
  s.run_s(10 * 60);
  TEST_ASSERT_TRUE(s.boats[1].link(s.t) != LinkPhase::IN_RANGE);
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(1)));   // carried by boat 0
}

// SOS from a boat two steps out: land answers, the answer comes back, light goes green.
void test_sos_from_out_of_range_gets_signed_answer() {
  Sim& s = *sim;
  s.setup(3);
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.both(1, 2, true);                         // boat 2 only hears boat 1
  s.run_s(60);
  s.boats[2].trigger_sos(1, 555, s.t);
  s.run_s(20);
  TEST_ASSERT_TRUE(s.land_sos >= 1);
  TEST_ASSERT_TRUE(s.gw.sos_acked() >= 1);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.boats[2].sos_phase());
  TEST_ASSERT_EQUAL((int)LedPattern::SOS_ACKED, (int)s.boats[2].led(s.t));
  TEST_ASSERT_EQUAL(0, (int)s.gw.sos_bad_sig());
}

// SOS cancel reaches land through the same repeats.
void test_sos_cancel_reaches_land() {
  Sim& s = *sim;
  s.setup(2);
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.run_s(30);
  s.boats[1].trigger_sos(0, 1, s.t);
  s.run_s(5);
  s.boats[1].cancel_sos(s.t);
  s.run_s(5);
  TEST_ASSERT_TRUE(s.land_cancel >= 1);
}

// A docked boat not on a journey still carries neighbours, but never sends its own position.
void test_boat_off_journey_relays_but_keeps_position_private() {
  Sim& s = *sim;
  s.setup(2, /*journey=*/false);
  s.boats[1].set_journey(true);
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.run_s(10 * 60);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(1)));
  TEST_ASSERT_FALSE(s.land_srcs_with_position.count(Sim::src_of(0)));
}

// Two in-range boats hearing the same neighbour don't both keep carrying it.
void test_two_carriers_share_the_work() {
  Sim& s = *sim;
  s.setup(3);
  s.both(0, GW, true);
  s.both(1, GW, true);
  s.both(0, 1, true);
  s.both(2, 0, true);
  s.both(2, 1, true);
  s.run_s(20 * 60);
  const uint32_t carried = s.boats[0].stats().relayed_entries + s.boats[1].stats().relayed_entries;
  const uint32_t sent    = s.boats[2].stats().tx_pos;
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(2)));
  // Without overhearing, each of boat 2's locations would be carried twice.
  TEST_ASSERT_TRUE(carried < 2 * sent);
}

// Channel load stays low with a fuller fleet.
void test_airtime_budget_eight_boats() {
  Sim& s = *sim;
  s.setup(8);
  for (int i = 0; i < 4; ++i) s.both(i, GW, true);
  for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) if (i != j) s.link[i][j] = true;
  s.run_s(30 * 60);
  // ~8 boats x 15 locations + 60 beacons in 30 min; allow headroom for repeats.
  TEST_ASSERT_TRUE(s.airtime_frames < 300);
  for (int i = 4; i < 8; ++i) TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(i)));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_out_of_range_boats_reach_land_through_in_range_boat);
  RUN_TEST(test_boat_sailing_out_switches_to_mesh);
  RUN_TEST(test_one_way_link_is_not_in_range);
  RUN_TEST(test_sos_from_out_of_range_gets_signed_answer);
  RUN_TEST(test_sos_cancel_reaches_land);
  RUN_TEST(test_boat_off_journey_relays_but_keeps_position_private);
  RUN_TEST(test_two_carriers_share_the_work);
  RUN_TEST(test_airtime_budget_eight_boats);
  return UNITY_END();
}

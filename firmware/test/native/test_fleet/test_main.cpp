// Fleet simulation: several BoatNodes and one to four GatewayNodes share one simulated
// channel. `link[a][b]` says whether b hears a. Time runs in 10 ms steps, and a
// frame arrives once its time on air is over; frames don't collide here.
// This exercises the whole scheme end to end without radios.

#include <unity.h>
#include <string.h>
#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "node/boat_node.h"
#include "node/gateway_node.h"

namespace {

constexpr int MAXN = 8;            // boats; gateways are at index MAXN and up
constexpr int GW = MAXN;
constexpr int MAXG = 4;
constexpr uint16_t GW_SRC = 0xFFF0;

struct Sim {
  BoatNode    boats[MAXN];
  int         n = 0;
  GatewayNode gws[MAXG];
  GatewayNode& gw = gws[0];
  int         n_gw = 1;
  bool        link[MAXN + MAXG][MAXN + MAXG] = {};
  uint32_t    t = 0;
  std::set<std::pair<uint16_t, uint16_t>> land_loc;   // (src, seq) of locations land got
  std::set<uint16_t> land_srcs;                       // boats land has a location for
  std::set<uint16_t> land_srcs_with_position;
  std::map<std::pair<uint16_t, uint16_t>, uint32_t> true_locs;   // (src, seq) of locations that say where a boat is, and when it sent them
  std::map<uint16_t, uint32_t> land_newest;           // when the newest of those that land has was sent
  void landed(uint16_t src, uint16_t seq) {
    const auto it = true_locs.find({src, seq});
    if (it != true_locs.end() && it->second >= land_newest[src]) land_newest[src] = it->second;
  }
  int land_sos = 0, land_cancel = 0;
  uint32_t airtime_frames = 0;
  int      gps_boats = 0;                              // the first so many boats have GPS time
  struct Flying { uint32_t at; int from; std::vector<uint8_t> f; };
  std::vector<Flying> flying;
  struct Sent { int from; uint32_t at, ms; };
  std::vector<Sent> sent_locations, sent_by_land;
  uint32_t busy_until[MAXN + MAXG] = {};

  static uint16_t src_of(int i) { return (uint16_t)(100 + i); }
  static void key_of(uint16_t src, uint8_t k[16]) { for (int i = 0; i < 16; ++i) k[i] = (uint8_t)(src * 7 + i); }

  static bool lookup(uint16_t src, uint8_t k[16], void*) {
    if (src < 100 || src >= 100 + MAXN) return false;
    key_of(src, k);
    return true;
  }
  static void sink(const Frame& f, const uint8_t*, size_t, float, void* ctx) {
    Sim* s = static_cast<Sim*>(ctx);
    if (f.hdr.type == PKT_POS || f.hdr.type == PKT_RELAY || f.hdr.type == PKT_PACK) {
      s->land_loc.insert({f.hdr.src, f.hdr.seq});
      s->land_srcs.insert(f.hdr.src);
      if (f.hdr.flags & FLAG_JOURNEY) s->land_srcs_with_position.insert(f.hdr.src);
      s->landed(f.hdr.src, f.hdr.seq);
      for (uint8_t i = 0; i < f.n_entries; ++i) {
        s->land_loc.insert({f.entries[i].src, f.entries[i].seq});
        s->land_srcs.insert(f.entries[i].src);
        s->land_srcs_with_position.insert(f.entries[i].src);
        s->landed(f.entries[i].src, f.entries[i].seq);
      }
    }
    if (f.hdr.type == PKT_SOS) s->land_sos++;
    if (f.hdr.type == PKT_CANCEL) s->land_cancel++;
  }

  void setup(int boats, bool journey = true, int gateways = 1) {
    n = boats;
    n_gw = gateways;
    for (int i = 0; i < n; ++i) {
      BoatConfig c; c.src = src_of(i); key_of(c.src, c.key);
      boats_begin(i, c);
      this->boats[i].set_journey(journey);
      this->boats[i].set_fix(true, 95000000 + i * 1000, 792000000, 200, 9000);
      this->boats[i].set_battery(80);
    }
    for (int g = 0; g < n_gw; ++g) {
      gws[g].begin((uint16_t)(GW_SRC + g), &Sim::lookup, &Sim::sink, this, 0);
      gws[g].set_unix_time(1766220000, 0);
    }
  }
  void boats_begin(int i, const BoatConfig& c) { boats[i].begin(c, t + i * 37); }

  void both(int a, int b, bool on) { link[a][b] = on; link[b][a] = on; }

  void send(int from, const uint8_t* buf, size_t len) {
    airtime_frames++;
    flying.push_back({t + airtime_ms(len), from, std::vector<uint8_t>(buf, buf + len)});
    busy_until[from] = t + airtime_ms(len);
    if (from >= GW) sent_by_land.push_back({from, t, airtime_ms(len)});
    if (from < GW && (buf[2] == PKT_POS || buf[2] == PKT_RELAY || buf[2] == PKT_PACK)) {
      sent_locations.push_back({from, t, airtime_ms(len)});
      Frame f;
      if (decode(buf, len, &f) == DecOk && f.hdr.flags & FLAG_JOURNEY && f.hdr.flags & FLAG_GPS_FIX) true_locs[{f.hdr.src, f.hdr.seq}] = t;
    }
  }
  void deliver(int from, const uint8_t* buf, size_t len) {
    const uint32_t began = t - airtime_ms(len);
    for (int to = 0; to < n; ++to)
      if (to != from && link[from][to] && (int32_t)(busy_until[to] - began) <= 0) boats[to].on_rx(buf, len, 0.0f, t);   // not while it sent itself
    for (int g = 0; g < n_gw; ++g)
      if (from != GW + g && link[from][GW + g]) gws[g].on_rx(buf, len, 0.0f, t);
  }

  void step() {
    uint8_t buf[MAX_FRAME_LEN];
    for (size_t k = 0; k < flying.size();) {
      if (flying[k].at > t) { ++k; continue; }
      const Flying x = flying[k];
      flying.erase(flying.begin() + k);
      deliver(x.from, x.f.data(), x.f.size());
    }
    if (t % 1000 == 0) {
      for (int g = 0; g < n_gw; ++g) gws[g].set_unix_time(1766220000 + t / 1000, t);
      for (int i = 0; i < gps_boats; ++i) boats[i].set_unix_time(1766220000 + t / 1000, t);
    }
    for (int i = 0; i < n; ++i) {
      if (t < busy_until[i]) continue;
      boats[i].tick(t);
      size_t len = boats[i].peek_tx(buf, t);
      if (len) { boats[i].tx_done(); send(i, buf, len); }
    }
    for (int g = 0; g < n_gw; ++g) {
      if (t < busy_until[GW + g]) continue;
      gws[g].tick(t);
      size_t len = gws[g].peek_tx(buf);
      if (len) { gws[g].tx_done(); send(GW + g, buf, len); }
    }
    t += 10;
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
  s.gps_boats = 3;
  s.run_s(10 * 60);

  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED,  (int)s.boats[1].link(s.t));
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED,  (int)s.boats[2].link(s.t));
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(1)));
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(2)));
  TEST_ASSERT_TRUE(s.boats[0].stats().relayed_entries >= 6);
  TEST_ASSERT_EQUAL((int)LightCode::PASSED_ON, (int)s.boats[1].light(s.t));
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
  TEST_ASSERT_EQUAL((int)LightCode::SOS_ANSWERED, (int)s.boats[2].light(s.t));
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

// Docked in harbour, off journey, nobody to carry: hardly a word, and still in range.
void test_docked_boat_is_nearly_silent() {
  Sim& s = *sim;
  s.setup(1, /*journey=*/false);
  s.gps_boats = 1;
  s.both(0, GW, true);
  s.run_s(10 * 60);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  const uint32_t before = s.boats[0].stats().tx_pos;
  s.run_s(60 * 60);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  TEST_ASSERT_TRUE(s.boats[0].stats().tx_pos - before <= 14);
}

// A radio that calls the channel busy for ever doesn't silence the boat.
void test_location_goes_out_after_four_given_up() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  b.set_journey(true);
  uint8_t buf[MAX_FRAME_LEN];
  int sent = 0;
  for (uint32_t t = 0; t < 15 * 60000; t += 10) {
    if (t % 1000 == 0) b.set_unix_time(1766220000 + t / 1000, t);
    b.tick(t);
    if (b.peek_tx(buf, t) && b.tx_anyway(200)) { b.tx_done(); ++sent; }
  }
  TEST_ASSERT_TRUE(sent >= 1);
}

// The later calls of a boat with no idea of the time have to be repeated too, though the frames are the same.
void test_repeats_later_calls_of_a_boat_without_time() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  Header h; h.type = PKT_SOS; h.src = 9; h.seq = 1; h.ttl = MESH_TTL_DEFAULT;
  uint8_t sos[MAX_FRAME_LEN], buf[MAX_FRAME_LEN];
  Location l; l.lat1e7 = 95000000; l.lon1e7 = 792000000;
  const size_t n = encode_sos(c.key, h, l, 0, 0, sos);
  int repeats = 0;
  for (uint32_t t = 0; t < 110000; t += 10) {
    if (t == 1000 || t == 43000 || t == 103000) b.on_rx(sos, n, 5.0f, t);
    b.tick(t);
    if (b.peek_tx(buf, t)) { repeats += buf[2] == PKT_SOS; b.tx_done(); }
  }
  TEST_ASSERT_EQUAL(3, repeats);
}

// Calls without end (forged ones, say) don't silence a boat's own locations.
void test_endless_calls_do_not_silence_locations() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  b.set_journey(true);
  uint8_t sos[MAX_FRAME_LEN], buf[MAX_FRAME_LEN];
  int own = 0;
  for (uint32_t t = 0; t < 20 * 60000; t += 10) {
    if (t % 1000 == 0) b.set_unix_time(1766220000 + t / 1000, t);
    if (t % 2400 == 0) {
      Header h; h.type = PKT_SOS; h.src = 9; h.seq = (uint16_t)(t / 2400); h.ts = t; h.ttl = MESH_TTL_DEFAULT;
      b.on_rx(sos, encode_sos(c.key, h, Location{}, 0, 0, sos), 5.0f, t);
    }
    b.tick(t);
    if (b.peek_tx(buf, t)) { own += buf[2] == PKT_POS; b.tx_done(); }
  }
  TEST_ASSERT_TRUE(own >= 7);                          // 10 in 20 min with the 120 s cycle
}

// At one location every 30 s each keeps the number of its own 30 s, also when a slot was missed or listened in.
void test_numbers_keep_to_the_time() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  b.set_journey(true);
  uint8_t buf[MAX_FRAME_LEN];
  Header h; h.type = PKT_BEACON; h.src = GW_SRC; h.ts = 1766220000; h.ttl = 1; h.flags = cycle_flags(1);
  b.on_rx(buf, encode_beacon(h, nullptr, 0, nullptr, 0, buf), 5.0f, 100);
  int sent = 0, wrong = 0;
  for (uint32_t t = 0; t < 60 * 60000; t += 10) {
    if (t % 1000 == 0) b.set_unix_time(1766220000 + t / 1000, t);
    if (t % 30000 == 14000) {                            // a neighbour in range that never carries us: we try other slots
      Header n; n.type = PKT_POS; n.src = 30; n.seq = (uint16_t)((1766220000 + t / 1000) / 30); n.ts = 1766220000 + t / 1000;
      n.flags = FLAG_IN_RANGE | FLAG_JOURNEY | cycle_flags(1);
      Location l; l.lat1e7 = 95000000; l.lon1e7 = 792000000; l.gw_hops = 0;
      uint8_t f[MAX_FRAME_LEN];
      b.on_rx(f, encode_pos(n, l, f), 5.0f, t);
    }
    b.tick(t);
    if (b.peek_tx(buf, t) && t % 7000 > 1500) {          // now and then the channel is busy for 1.5 s
      Frame f;
      decode(buf, POS_LEN, &f);
      wrong += f.hdr.seq != (uint16_t)((1766220000 + t / 1000) / 30);
      ++sent;
      b.tx_done();
    }
  }
  TEST_ASSERT_EQUAL(0, wrong);
  TEST_ASSERT_TRUE(sent >= 90);
  TEST_ASSERT_TRUE(b.stats().slot_moves >= 5);
}

// A clock that was a day ahead and is put right: go on at once, not tomorrow.
void test_clock_set_back() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  b.set_journey(true);
  uint8_t buf[MAX_FRAME_LEN];
  Header h; h.type = PKT_BEACON; h.src = GW_SRC; h.ts = 1766220000; h.ttl = 1; h.flags = cycle_flags(1);
  b.on_rx(buf, encode_beacon(h, nullptr, 0, nullptr, 0, buf), 5.0f, 0);
  int own = 0;
  for (uint32_t t = 0; t < 15 * 60000; t += 10) {
    if (t % 1000 == 0) b.set_unix_time(1766220000 + t / 1000 + (t < 60000 ? 86400 : 0), t);
    b.tick(t);
    if (b.peek_tx(buf, t)) { ++own; b.tx_done(); }
  }
  TEST_ASSERT_TRUE(own >= 26);
}

// Land's frames count only from land's own address.
void test_a_boat_cannot_speak_for_land() {
  BoatNode b;
  BoatConfig c; c.src = 7;
  b.begin(c, 0);
  uint8_t buf[MAX_FRAME_LEN];
  Header h; h.type = PKT_BEACON; h.src = 0x0042; h.ts = 1766220000; h.ttl = 1; h.flags = cycle_flags(3);
  const AckRef me = {7, 1};
  b.on_rx(buf, encode_beacon(h, &me, 1, nullptr, 0, buf), 5.0f, 1000);
  TEST_ASSERT_EQUAL((int)LinkPhase::ISOLATED, (int)b.link(1000));
  TEST_ASSERT_EQUAL(CYCLE_CODE_DEFAULT, b.cycle_code());
  h.src = GW_SRC;
  b.on_rx(buf, encode_beacon(h, &me, 1, nullptr, 0, buf), 5.0f, 2000);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)b.link(2000));
  TEST_ASSERT_EQUAL(3, b.cycle_code());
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
  s.gps_boats = 8;
  for (int i = 0; i < 4; ++i) s.both(i, GW, true);
  for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) if (i != j) s.link[i][j] = true;
  s.run_s(30 * 60);
  // one location per boat and two frames from land every 30 s
  TEST_ASSERT_TRUE(s.airtime_frames <= 8 * 61 + 124);
  TEST_ASSERT_TRUE(s.airtime_frames >= 8 * 57 + 118);
  for (int i = 4; i < 8; ++i) TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(i)));
}

// With GPS time no two boats ever send a location at the same time, and none during land's window.
void test_slots_never_overlap() {
  Sim& s = *sim;
  s.setup(8);
  s.gps_boats = 8;
  for (int i = 0; i < 4; ++i) s.both(i, GW, true);
  for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) if (i != j) s.link[i][j] = true;
  s.run_s(10 * 60);
  s.sent_locations.clear();
  s.run_s(20 * 60);
  TEST_ASSERT_TRUE(s.sent_locations.size() > 8 * 18);
  for (size_t i = 0; i < s.sent_locations.size(); ++i) {
    const auto& a = s.sent_locations[i];
    TEST_ASSERT_TRUE(a.at % BLOCK_MS >= LAND_WINDOW_MS);
    if (i) TEST_ASSERT_TRUE(s.sent_locations[i - 1].at + s.sent_locations[i - 1].ms <= a.at);
  }
}

// The GPS receiver is woken by it: right before each send it has to say "now", and 20 s before nearly every one "in 20 s".
void test_a_boat_knows_when_it_sends_next() {
  Sim& s = *sim;
  s.setup(8);
  TEST_ASSERT_EQUAL(0, s.boats[0].next_location_in(0));      // no clock yet
  s.gps_boats = 8;
  for (int i = 0; i < 4; ++i) s.both(i, GW, true);
  for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) if (i != j) s.link[i][j] = true;
  s.run_s(5 * 60);
  s.sent_locations.clear();
  std::vector<uint32_t> in[8];                               // what each said, every 10 ms
  const uint32_t from = s.t;
  while (s.t < from + 30 * 60 * 1000) {
    for (int i = 0; i < 8; ++i) in[i].push_back(s.boats[i].next_location_in(s.t));
    s.step();
  }
  int early = 0, all = 0;
  for (const auto& x : s.sent_locations) {
    const size_t k = (x.at - from) / 10;
    TEST_ASSERT_TRUE(in[x.from][k] <= 20);
    if (k < 2000) continue;
    ++all;
    if (in[x.from][k - 2000] >= 19980 && in[x.from][k - 2000] <= 20020) ++early;
  }
  TEST_ASSERT_TRUE(all > 8 * 28 && early * 100 >= all * 95);
}

// Four Pis in reach of the same boats: each sends in its own turn, and the boats' slots keep clear of all of them.
// Two boats' ids put them on the last slots of the block, which three of the Pis use: they move.
void test_four_pis_take_turns() {
  Sim& s = *sim;
  s.setup(8, true, 4);
  s.gps_boats = 8;
  for (int i = 0; i < 2; ++i) {
    BoatConfig c; c.src = (uint16_t)(3 * SLOTS_PER_BLOCK + 56 - i * 3); Sim::key_of(c.src, c.key);   // slots 56 and 53 of a block
    s.boats[7 - i].begin(c, 0);
    s.boats[7 - i].set_journey(true);
    s.boats[7 - i].set_fix(true, 95000000, 792000000, 200, 9000);
  }
  for (int i = 0; i < 8; ++i) for (int g = 0; g < 4; ++g) s.both(i, GW + g, true);
  for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) if (i != j) s.link[i][j] = true;
  s.run_s(10 * 60);
  s.sent_locations.clear();
  s.sent_by_land.clear();
  s.run_s(20 * 60);
  TEST_ASSERT_EQUAL(40 * 4 * 2, s.sent_by_land.size());            // a beacon and a map from each in every block
  TEST_ASSERT_TRUE(s.sent_locations.size() > 8 * 18);
  std::vector<Sim::Sent> all = s.sent_locations;
  all.insert(all.end(), s.sent_by_land.begin(), s.sent_by_land.end());
  std::sort(all.begin(), all.end(), [](const Sim::Sent& a, const Sim::Sent& b) { return a.at < b.at; });
  for (size_t i = 1; i < all.size(); ++i) TEST_ASSERT_TRUE(all[i - 1].at + all[i - 1].ms <= all[i].at);
  for (int i = 0; i < 8; ++i) TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[i].link(s.t));
}

// With one Pi nothing changes for the boats: the last slots of a block are theirs.
void test_with_one_pi_boats_keep_the_last_slots() {
  Sim& s = *sim;
  s.setup(1);
  s.gps_boats = 1;
  BoatConfig c; c.src = 169; Sim::key_of(c.src, c.key);             // 169 % 57 = 55
  s.boats[0].begin(c, 0);
  s.boats[0].set_journey(true);
  s.both(0, GW, true);
  s.run_s(10 * 60);
  TEST_ASSERT_EQUAL(55, s.boats[0].slot() % SLOTS_PER_BLOCK);
}

// A boat without GPS time takes the time from beacons, whichever turn they come in.
void test_time_from_a_pi_with_a_later_turn() {
  for (int g = 0; g < 4; ++g) {
    tearDown(); setUp();
    Sim& s = *sim;
    s.setup(2, true, 4);
    s.gps_boats = 1;
    s.both(0, GW + g, true); s.both(1, GW + g, true);
    s.both(0, 1, true);
    s.run_s(10 * 60);
    TEST_ASSERT_TRUE(s.boats[1].slotted());
    s.sent_locations.clear();
    s.run_s(10 * 60);
    for (const auto& a : s.sent_locations) {
      const uint32_t in = a.at % BLOCK_MS;
      TEST_ASSERT_TRUE(in >= LAND_WINDOW_MS && (in - LAND_WINDOW_MS) % SLOT_MS < 120);
    }
  }
}

// Only one Pi hears the boat between: it goes on carrying nothing twice because the other Pi lacks it.
void test_a_pi_that_lacks_a_location_does_not_ask_for_what_another_has() {
  size_t sent[2];
  for (int two = 0; two < 2; ++two) {
    tearDown(); setUp();
    Sim& s = *sim;
    s.setup(3, true, 1 + two);
    s.gps_boats = 3;
    s.both(0, GW, true);
    s.both(1, 0, true); s.both(2, 0, true);
    if (two) s.link[GW + 1][0] = true;                             // the boat hears the second Pi, which hears nobody
    s.run_s(30 * 60);
    sent[two] = s.sent_locations.size();
    TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(2)));
  }
  TEST_ASSERT_TRUE(sent[1] <= sent[0] + 4);
}

// The boat sails from one village to the next: in range all along, and the call reaches land through either Pi.
void test_boat_sails_from_one_pi_to_the_next() {
  Sim& s = *sim;
  s.setup(1, true, 2);
  s.gps_boats = 1;
  s.both(0, GW, true);
  s.run_s(5 * 60);
  s.both(0, GW + 1, true);
  s.run_s(5 * 60);
  s.both(0, GW, false);
  for (int i = 0; i < 20; ++i) { s.run_s(30); TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t)); }
  s.boats[0].trigger_sos(1, 555, s.t);
  s.run_s(20);
  TEST_ASSERT_TRUE(s.land_sos >= 1);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.boats[0].sos_phase());
}

// A Pi that starts to send in the boat's own slot: the boat is sending just then and never hears it, unless it
// listens there now and then.
void test_boat_finds_the_pi_that_sends_in_its_slot() {
  const uint16_t ids[] = {51 + 57, 53 + 57, 55 + 57};
  for (int k = 0; k < 3; ++k) {
    tearDown(); setUp();
    Sim& s = *sim;
    s.setup(1, true, 4);
    s.gps_boats = 1;
    BoatConfig c; c.src = ids[k]; Sim::key_of(c.src, c.key);
    s.boats[0].begin(c, 0);
    s.boats[0].set_journey(true);
    s.boats[0].set_fix(true, 95000000, 792000000, 200, 9000);
    s.both(0, GW, true);
    s.run_s(10 * 60);
    TEST_ASSERT_EQUAL(ids[k] % 57, s.boats[0].slot() % SLOTS_PER_BLOCK);
    s.both(0, GW, false);
    s.both(0, GW + 3 - k, true);                                   // on to the next village, whose Pi has the turn at that slot
    s.run_s(9 * 60);
    TEST_ASSERT_TRUE(slot_turn(s.boats[0].slot()) != 3 - k);
    TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));
  }
}

// Two boats whose ids fall on the same slot notice, and one moves away.
void test_two_boats_on_one_slot_part() {
  Sim& s = *sim;
  s.setup(3);
  s.gps_boats = 3;
  BoatConfig c; c.src = (uint16_t)(Sim::src_of(1) + cycle_slots(CYCLE_CODE_MAX)); Sim::key_of(c.src, c.key);
  s.boats[2].begin(c, 0);
  s.boats[2].set_journey(true);
  for (int i = 0; i < 3; ++i) s.both(i, GW, true);
  s.both(0, 1, true); s.both(0, 2, true); s.both(1, 2, true);
  s.run_s(3 * 60);
  s.run_s(27 * 60);
  TEST_ASSERT_TRUE(s.boats[1].slot() != s.boats[2].slot());
}

// Land -- boat 0 -- boat 1 -- boat 2: the last one's position takes two carries.
void test_position_from_two_steps_out_reaches_land() {
  Sim& s = *sim;
  s.setup(3);
  s.gps_boats = 3;
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.both(1, 2, true);
  s.run_s(12 * 60);
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(2)));
  TEST_ASSERT_EQUAL((int)LinkPhase::RELAYED, (int)s.boats[2].link(s.t));
}

// Boats without GPS time and with land's old beacon (no cycle in its flags) still send, at random.
// Six low boats in a row, each only in reach of the next: the last one's position and SOS still get to land.
void test_position_and_sos_from_six_steps_out() {
  Sim s;
  s.setup(6);
  s.gps_boats = 6;
  s.both(0, GW, true);
  for (int i = 0; i + 1 < 6; ++i) s.both(i, i + 1, true);
  s.run_s(12 * 60);
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(5)));
  s.boats[5].trigger_sos(0, 0, s.t);
  s.run_s(30);
  TEST_ASSERT_TRUE(s.land_sos >= 1);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.boats[5].sos_phase());
}

// Eight steps out is more than the first calls may be repeated; the later ones may.
void test_sos_from_eight_steps_out() {
  Sim s;
  s.setup(8);
  s.gps_boats = 8;
  s.both(0, GW, true);
  for (int i = 0; i + 1 < 8; ++i) s.both(i, i + 1, true);
  s.run_s(120);
  s.boats[7].trigger_sos(0, 0, s.t);
  s.run_s(150);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.boats[7].sos_phase());
}

// A caller that everyone hears but that hears nobody: the fleet repeats its new calls, not every send.
static void deaf_caller(bool knows_time) {
  Sim s;
  s.setup(6);
  s.gps_boats = knows_time ? 6 : 5;
  s.both(0, GW, true);
  for (int i = 0; i < 5; ++i) for (int k = 0; k < i; ++k) s.both(i, k, true);
  for (int i = 0; i < 5; ++i) s.link[5][i] = true;
  s.run_s(120);
  uint32_t before = 0, after = 0;
  for (int i = 0; i < 5; ++i) before += s.boats[i].stats().tx_repeat;
  s.boats[5].trigger_sos(0, 0, s.t);
  s.run_s(80);
  for (int i = 0; i < 5; ++i) after += s.boats[i].stats().tx_repeat;
  TEST_ASSERT_TRUE(s.boats[5].stats().tx_sos >= 15);
  TEST_ASSERT_TRUE(after - before < 60);
}
void test_a_deaf_caller_does_not_fill_the_channel() { deaf_caller(true); }
void test_nor_does_one_without_the_time() { deaf_caller(false); }

// Boats 1 and 2 are both one step out. 1 can no longer get through to the boat in range, 2 can: 2 carries for 1.
void test_a_boat_as_far_out_carries_when_the_way_in_is_one_way() {
  Sim s;
  s.setup(3);
  s.gps_boats = 3;
  s.both(0, GW, true);
  s.link[0][1] = true;                        // 1 hears 0, but 0 doesn't hear 1: say, a noisy engine beside 0's radio
  s.both(0, 2, true);
  s.both(1, 2, true);
  s.run_s(8 * 60);
  TEST_ASSERT_TRUE(s.land_srcs_with_position.count(Sim::src_of(1)));
}

// Nobody hears the caller until its boat has turned: it doesn't wait minutes before it calls again.
void test_sos_from_a_boat_nobody_hears_at_first() {
  Sim s;
  s.setup(2);
  s.both(0, GW, true);
  s.run_s(200);
  s.boats[1].trigger_sos(0, 0, s.t);
  s.run_s(70);
  TEST_ASSERT_EQUAL(0, s.land_sos);
  s.both(0, 1, true);
  s.run_s(12);
  TEST_ASSERT_TRUE(s.land_sos >= 1);
  TEST_ASSERT_EQUAL((int)SosPhase::ACKED, (int)s.boats[1].sos_phase());
}

// One boat between a caller and land. It hears a call made at `call_ts` at 100 s, and just then (or `answer_s` before it)
// an answer to that boat's SOS. Does it pass the call on?
static bool passes_on(uint32_t call_ts, uint32_t answer_s = 0, uint16_t answer_from = GW_SRC, uint8_t ttl = MESH_TTL_DEFAULT,
                      uint16_t answer_seq = 7, bool answered_again = false) {
  constexpr uint32_t T0 = 1766220000;
  BoatNode b;
  BoatConfig c; c.src = 100; Sim::key_of(c.src, c.key);
  b.begin(c, 0);
  b.set_unix_time(T0, 0);
  uint8_t key[16], call[MAX_FRAME_LEN], answer[MAX_FRAME_LEN], out[MAX_FRAME_LEN];
  Sim::key_of(200, key);
  Header h; h.type = PKT_SOS; h.src = 200; h.seq = 7; h.ts = call_ts ? T0 + call_ts : 0; h.ttl = ttl;
  const size_t n = encode_sos(key, h, Location{}, 0, 0, call);
  Header a; a.type = PKT_ACK; a.src = answer_from; a.seq = 1; a.ts = T0 + 9999;
  const size_t m = encode_ack(key, a, 200, answer_seq, SOS_RECEIVED, answer);
  for (uint32_t t = 0; t < 115000; t += 10) {
    if (t == 100000) b.on_rx(call, n, 5, t);
    if (t == 100010 - answer_s * 1000) b.on_rx(answer, m, 5, t);
    if (answered_again && t == 100010) { answer[6] ^= 1; bump_hops(answer, m); b.on_rx(answer, m, 5, t); }   // another frame
    b.tick(t);
    while (b.peek_tx(out, t)) { if (out[2] == PKT_SOS) return true; b.tx_done(); }
  }
  return false;
}
void test_an_answered_call_is_not_passed_on() {
  TEST_ASSERT_FALSE(passes_on(99));                                        // heard while our repeat waited
  TEST_ASSERT_FALSE(passes_on(95, 3));                                     // the answer came round quicker than the call
  TEST_ASSERT_FALSE(passes_on(99, 12, GW_SRC, MESH_TTL_DEFAULT, 7, true)); // its second call, and more answers are about
  TEST_ASSERT_TRUE(passes_on(99, 0, GW_SRC, MESH_TTL_DEFAULT, 6));         // the answer to another SOS of that boat
}
// Boats can't check an answer. The worst that forged ones can do is to stop the first two calls.
void test_an_answer_never_silences_a_caller() {
  TEST_ASSERT_TRUE(passes_on(99, 12));                                     // its next call: no answer has got there
  TEST_ASSERT_TRUE(passes_on(99, 0, GW_SRC, MESH_TTL_MAX));                // called twice in vain: whatever anyone says
  TEST_ASSERT_TRUE(passes_on(99, 12, GW_SRC, MESH_TTL_MAX, 7, true));      // and however often
  TEST_ASSERT_TRUE(passes_on(99, 12, GW_SRC, 4, 7, true));                 // older firmware, whose later calls say no more
  TEST_ASSERT_TRUE(passes_on(60, 12));                                     // a clock 40 s behind: its new calls look old
  TEST_ASSERT_TRUE(passes_on(0));                                          // no time in the call: it can't be told from the next
  TEST_ASSERT_TRUE(passes_on(99, 0, 300));                                 // not from land's address
}

// A caller one step out, and someone beside the boat between who answers in land's name all the time.
static uint32_t land_has_it_after_s(int8_t battery, uint32_t clock_behind_s) {
  Sim s;
  s.setup(2);
  s.gps_boats = 1;
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.run_s(120);
  s.boats[1].set_battery(battery);
  s.boats[1].set_unix_time(1766220000 + s.t / 1000 - clock_behind_s, s.t);
  s.boats[1].trigger_sos(0, 0, s.t);
  uint8_t key[16] = {}, buf[MAX_FRAME_LEN];
  for (uint16_t i = 0; i < 400; ++i) {
    if (s.land_sos) return i;
    Header a; a.type = PKT_ACK; a.src = GW_SRC; a.seq = 1000 + i; a.ts = 1766220000 + s.t / 1000;
    const size_t n = encode_ack(key, a, Sim::src_of(1), s.boats[1].sos_seq(), SOS_RECEIVED, buf);
    s.boats[0].on_rx(buf, n, 5, s.t);
    s.run_s(1);
  }
  return 9999;
}
void test_forged_answers_hold_a_call_back_for_less_than_a_minute() {
  TEST_ASSERT_TRUE(land_has_it_after_s(80, 0) <= 50);
  TEST_ASSERT_TRUE(land_has_it_after_s(5, 0) <= 50);
  TEST_ASSERT_TRUE(land_has_it_after_s(80, 3600) <= 50);
}

// 16 boats call within a second. The boat between passes every call on, and on a channel that is never
// free it stops waiting after 10 s.
void test_a_crowd_of_callers_gets_through_one_boat() {
  for (int busy = 0; busy < 2; ++busy) {
    BoatNode b;
    BoatConfig c; c.src = 7;
    b.begin(c, 0);
    uint8_t call[MAX_FRAME_LEN], out[MAX_FRAME_LEN];
    std::set<uint16_t> passed;
    uint8_t tries = 0;
    uint32_t next = 0, last = 0, sending_until = 0;
    for (uint32_t t = 0; t < 60000; t += 10) {
      if (t < 800 && t % 50 == 0) {
        Header h; h.type = PKT_SOS; h.src = 300 + t / 50; h.seq = 1; h.ts = 1766220000; h.ttl = MESH_TTL_DEFAULT;
        b.on_rx(call, encode_sos(c.key, h, Location{}, 0, 0, call), 5, t);
      }
      b.tick(t);
      if (t < sending_until || (int32_t)(t - next) < 0) continue;
      const size_t n = b.peek_tx(out, t);
      if (!n) continue;
      if (busy && !b.tx_anyway(tries)) { ++tries; next = t + b.tx_backoff_ms(); continue; }
      tries = 0;
      if (out[2] == PKT_SOS) { passed.insert(out[4] | out[5] << 8); last = t; }
      b.tx_done();
      sending_until = t + airtime_ms(n);
    }
    TEST_ASSERT_EQUAL(16, passed.size());
    TEST_ASSERT_TRUE(last < (busy ? 20000u : 8000u));
  }
}

void test_without_a_clock_boats_send_at_random() {
  Sim& s = *sim;
  s.setup(2);
  s.both(0, 1, true);                         // no land at all
  s.run_s(10 * 60);
  TEST_ASSERT_FALSE(s.boats[0].slotted());
  TEST_ASSERT_TRUE(s.boats[0].stats().tx_pos >= 4 && s.boats[0].stats().tx_pos <= 6);
}

// A restarted boat goes on counting from where it was, so its positions aren't taken for old ones.
void test_restart_does_not_repeat_sequence_numbers() {
  Sim& s = *sim;
  s.setup(2);
  s.gps_boats = 2;
  s.both(0, GW, true);
  s.both(0, 1, true);
  s.run_s(10 * 60);
  s.boats[1] = BoatNode();
  BoatConfig c; c.src = Sim::src_of(1); Sim::key_of(c.src, c.key);
  s.boats[1].begin(c, s.t);
  s.boats[1].set_journey(true);
  s.boats[1].set_fix(true, 95000000, 792000000, 0, 0);
  const size_t before = s.land_loc.size();
  s.run_s(5 * 60);
  int fresh = 0;
  for (auto& k : s.land_loc) fresh += k.first == Sim::src_of(1);
  TEST_ASSERT_TRUE(s.land_loc.size() >= before + 8);   // both boats' new positions are new to land
  TEST_ASSERT_TRUE(fresh >= 11);
}

// ---- the status light in a fleet: docs/boatnode-light.md

static LightCode light_of(Sim& s, int i) { return s.boats[i].light(s.t); }

// A boat sails away from land, first to where only a neighbour hears it, then to where nobody does.
void test_light_follows_a_boat_out_to_sea() {
  Sim& s = *sim;
  s.setup(2);
  s.gps_boats = 2;
  s.both(0, GW, true); s.both(1, GW, true); s.both(0, 1, true);
  TEST_ASSERT_EQUAL((int)LightCode::NOT_TRACKED, (int)light_of(s, 1));       // nobody has heard it yet
  s.run_s(4 * 60);
  TEST_ASSERT_EQUAL((int)LightCode::TRACKED, (int)light_of(s, 1));

  s.both(1, GW, false);
  s.run_s(7 * 60);
  TEST_ASSERT_EQUAL((int)LightCode::PASSED_ON, (int)light_of(s, 1));
  TEST_ASSERT_EQUAL((int)LightCode::TRACKED, (int)light_of(s, 0));

  s.both(0, 1, false);
  const uint32_t left = s.t;
  while (light_of(s, 1) != LightCode::NOT_TRACKED && s.t - left < 20 * 60000) s.step();
  TEST_ASSERT_TRUE(s.t - left <= PROOF_MAX_AGE_MS + 1000);                   // within 5 minutes
}

// The green flash may never say more than land knows. Eight boats, links that come and go, some without a fix for a
// while, some ending their journey: whenever a boat shows it, land has a position of it from the last 5 minutes.
void test_tracked_is_never_shown_without_a_position_on_land() {
  uint32_t rnd = 12345;
  auto r = [&](uint32_t n) { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd % n; };
  uint32_t shown = 0, passed = 0, passed_and_there = 0, dark_but_there = 0, checks = 0;
  for (int run = 0; run < 6; ++run) {
    Sim s;
    s.setup(8, true, 1 + run % 2);
    s.gps_boats = 8;
    bool journey[8], fix[8];
    for (int i = 0; i < 8; ++i) journey[i] = fix[i] = true;
    for (int minute = 0; minute < 90; ++minute) {
      const int a = r(8), b = r(8);
      s.both(a, GW + r(s.n_gw), r(3) == 0);
      if (a != b) s.both(a, b, r(3) != 0);
      if (r(6) == 0) { fix[b] = !fix[b]; s.boats[b].set_fix(fix[b], 95000000, 792000000, 0, 0); }
      if (r(10) == 0) { journey[a] = !journey[a]; s.boats[a].set_journey(journey[a]); }
      for (int k = 0; k < 60; ++k) {
        s.run_s(1);
        for (int i = 0; i < 8; ++i) {
          const auto at = s.land_newest.find(Sim::src_of(i));
          const bool there = at != s.land_newest.end() && at->second && s.t - at->second <= PROOF_MAX_AGE_MS + 1000;
          const LightCode c = light_of(s, i);
          ++checks;
          if (c == LightCode::TRACKED) { ++shown; TEST_ASSERT_TRUE(there); TEST_ASSERT_TRUE(journey[i]); }
          if (c == LightCode::PASSED_ON) { ++passed; passed_and_there += there; TEST_ASSERT_TRUE(journey[i]); }
          if (c == LightCode::NOT_TRACKED && journey[i] && there) ++dark_but_there;
        }
      }
    }
  }
  TEST_ASSERT_TRUE(shown > checks / 5);                    // and it is shown a good part of the time
  TEST_ASSERT_TRUE(passed > checks / 50);
  TEST_ASSERT_TRUE(passed_and_there * 10 >= passed * 9);   // "passed on" is no proof, but mostly true
  TEST_ASSERT_TRUE(dark_but_there < checks / 5);
}

// The village's internet goes down: the Pi still hears the boats, but nobody on land sees them.
void test_light_when_the_pi_has_no_internet() {
  Sim& s = *sim;
  s.setup(2);
  s.gps_boats = 2;
  s.both(0, GW, true); s.both(1, GW, true); s.both(0, 1, true);
  s.run_s(4 * 60);
  TEST_ASSERT_EQUAL((int)LightCode::TRACKED, (int)light_of(s, 0));
  s.gw.set_offline(true);
  s.run_s(6 * 60);
  TEST_ASSERT_TRUE(light_of(s, 0) != LightCode::TRACKED && light_of(s, 1) != LightCode::TRACKED);
  TEST_ASSERT_EQUAL((int)LinkPhase::IN_RANGE, (int)s.boats[0].link(s.t));    // the mesh goes on as before
  s.gw.set_offline(false);
  s.run_s(2 * 60);
  TEST_ASSERT_EQUAL((int)LightCode::TRACKED, (int)light_of(s, 0));
}

// With a second Pi that has internet, that one's word counts.
void test_light_when_one_of_two_pis_has_no_internet() {
  Sim& s = *sim;
  s.setup(1, true, 2);
  s.gps_boats = 1;
  s.both(0, GW, true); s.both(0, GW + 1, true);
  s.gw.set_offline(true);
  s.run_s(6 * 60);
  TEST_ASSERT_EQUAL((int)LightCode::TRACKED, (int)light_of(s, 0));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_out_of_range_boats_reach_land_through_in_range_boat);
  RUN_TEST(test_boat_sailing_out_switches_to_mesh);
  RUN_TEST(test_one_way_link_is_not_in_range);
  RUN_TEST(test_sos_from_out_of_range_gets_signed_answer);
  RUN_TEST(test_sos_cancel_reaches_land);
  RUN_TEST(test_boat_off_journey_relays_but_keeps_position_private);
  RUN_TEST(test_docked_boat_is_nearly_silent);
  RUN_TEST(test_location_goes_out_after_four_given_up);
  RUN_TEST(test_repeats_later_calls_of_a_boat_without_time);
  RUN_TEST(test_endless_calls_do_not_silence_locations);
  RUN_TEST(test_clock_set_back);
  RUN_TEST(test_numbers_keep_to_the_time);
  RUN_TEST(test_a_boat_cannot_speak_for_land);
  RUN_TEST(test_two_carriers_share_the_work);
  RUN_TEST(test_airtime_budget_eight_boats);
  RUN_TEST(test_slots_never_overlap);
  RUN_TEST(test_a_boat_knows_when_it_sends_next);
  RUN_TEST(test_four_pis_take_turns);
  RUN_TEST(test_with_one_pi_boats_keep_the_last_slots);
  RUN_TEST(test_time_from_a_pi_with_a_later_turn);
  RUN_TEST(test_a_pi_that_lacks_a_location_does_not_ask_for_what_another_has);
  RUN_TEST(test_boat_sails_from_one_pi_to_the_next);
  RUN_TEST(test_boat_finds_the_pi_that_sends_in_its_slot);
  RUN_TEST(test_two_boats_on_one_slot_part);
  RUN_TEST(test_position_from_two_steps_out_reaches_land);
  RUN_TEST(test_position_and_sos_from_six_steps_out);
  RUN_TEST(test_sos_from_eight_steps_out);
  RUN_TEST(test_a_deaf_caller_does_not_fill_the_channel);
  RUN_TEST(test_nor_does_one_without_the_time);
  RUN_TEST(test_a_boat_as_far_out_carries_when_the_way_in_is_one_way);
  RUN_TEST(test_sos_from_a_boat_nobody_hears_at_first);
  RUN_TEST(test_an_answered_call_is_not_passed_on);
  RUN_TEST(test_an_answer_never_silences_a_caller);
  RUN_TEST(test_forged_answers_hold_a_call_back_for_less_than_a_minute);
  RUN_TEST(test_a_crowd_of_callers_gets_through_one_boat);
  RUN_TEST(test_without_a_clock_boats_send_at_random);
  RUN_TEST(test_restart_does_not_repeat_sequence_numbers);
  RUN_TEST(test_light_follows_a_boat_out_to_sea);
  RUN_TEST(test_tracked_is_never_shown_without_a_position_on_land);
  RUN_TEST(test_light_when_the_pi_has_no_internet);
  RUN_TEST(test_light_when_one_of_two_pis_has_no_internet);
  return UNITY_END();
}

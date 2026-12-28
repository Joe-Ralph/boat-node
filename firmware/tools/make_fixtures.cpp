// Writes protocol/fixtures/v3_frames.json: frames built by the firmware's own
// encoder, so the Pi listener (Python) and backend (TypeScript) tests decode
// exactly what boats send.  Build + run from firmware/:
//   g++ -std=gnu++17 -Isrc src/mesh/*.cpp tools/make_fixtures.cpp -o /tmp/mkfx && /tmp/mkfx > ../protocol/fixtures/v3_frames.json
#include <stdio.h>
#include "mesh/codec.h"

static const uint8_t KEY[16] = {'B','o','a','t','N','o','d','e','B','e','n','c','h','K','e','y'};

static void emit(const char* name, const uint8_t* b, size_t n, bool last = false) {
  printf("    \"%s\": \"", name);
  for (size_t i = 0; i < n; ++i) printf("%02x", b[i]);
  printf("\"%s\n", last ? "" : ",");
}

int main() {
  uint8_t b[MAX_FRAME_LEN];
  Header h; Location l;
  l.lat1e7 = 95012345; l.lon1e7 = 792345678; l.spd_cms = 310; l.hdg_cdeg = 27000; l.batt_pc = 77; l.gw_hops = 0xFF;

  printf("{\n  \"key_hex\": \"");
  for (uint8_t k : KEY) printf("%02x", k);
  printf("\",\n  \"frames\": {\n");

  h = Header{}; h.type = PKT_POS; h.src = 101; h.seq = 7; h.ts = 1766220000; h.flags = FLAG_JOURNEY | FLAG_GPS_FIX | FLAG_RELAY_REQ;
  emit("pos_relay_req", b, encode_pos(h, l, b));

  RelayEntry e[2];
  e[0].src = 102; e[0].seq = 11; e[0].lat1e7 = 95100000; e[0].lon1e7 = 792400000; e[0].age_4s = 5; e[0].batt_pc = 60;
  e[1].src = 103; e[1].seq = 3;  e[1].lat1e7 = -337000000; e[1].lon1e7 = -1512000000; e[1].age_4s = 0; e[1].batt_pc = 0xFF;
  h = Header{}; h.type = PKT_RELAY; h.src = 100; h.seq = 41; h.ts = 1766220010; h.flags = FLAG_IN_RANGE | FLAG_JOURNEY | FLAG_GPS_FIX;
  Location own = l; own.gw_hops = 0;
  emit("relay_two", b, encode_relay(h, own, e, 2, b));

  h.flags = FLAG_IN_RANGE; Location hidden; hidden.batt_pc = 50; hidden.gw_hops = 0;
  emit("relay_off_journey", b, encode_relay(h, hidden, e, 1, b));

  h = Header{}; h.type = PKT_SOS; h.src = 101; h.seq = 4; h.ts = 1766220020; h.flags = FLAG_JOURNEY;
  size_t n = encode_sos(KEY, h, l, 1, 555, b);
  emit("sos", b, n);
  bump_hops(b, n);
  emit("sos_hop1", b, n);
  b[HDR_LEN] ^= 0x01; bump_hops(b, n);
  emit("sos_tampered", b, n);

  h = Header{}; h.type = PKT_CANCEL; h.src = 101; h.seq = 1; h.ts = 1766220030;
  emit("cancel", b, encode_cancel(KEY, h, 4, 555, b));

  h = Header{}; h.type = PKT_ACK; h.src = 0xFFF0; h.seq = 9; h.ts = 1766220025;
  emit("ack", b, encode_ack(KEY, h, 101, 4, SOS_RECEIVED, b));

  AckRef d[1] = {{100, 41}}; AckRef r[2] = {{102, 11}, {103, 3}};
  h = Header{}; h.type = PKT_BEACON; h.src = 0xFFF0; h.seq = 12; h.ts = 1766220040; h.ttl = 1;
  emit("beacon", b, encode_beacon(h, d, 1, r, 2, b));

  uint8_t bits[HAVE_BYTES] = {};
  bits[1] = 0x11;                                          // boats 8 (or 240) and 12
  h = Header{}; h.type = PKT_HAVE; h.src = 0xFFF0; h.seq = (uint16_t)(1766220030 / 30); h.ts = 1766220060; h.flags = 1 << FLAG_CYCLE_SHIFT; h.ttl = 1;
  emit("have", b, encode_have(h, bits, b));

  e[1].lat1e7 = 94900000; e[1].lon1e7 = 792300000; e[1].seq = 40;
  h = Header{}; h.type = PKT_PACK; h.src = 100; h.ts = 1766220010; h.seq = (uint16_t)(h.ts / 30); h.flags = FLAG_IN_RANGE | FLAG_JOURNEY | FLAG_GPS_FIX;
  e[0].seq = h.seq - 1; e[0].batt_pc = 7;               // made 20 s before
  e[1].seq = h.seq;
  emit("pack_two", b, encode_pack(h, own, e, 2, b), true);

  printf("  }\n}\n");
}

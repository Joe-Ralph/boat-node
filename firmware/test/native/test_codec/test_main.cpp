#include <unity.h>
#include <string.h>
#include "mesh/codec.h"
#include "mesh/crc16.h"

static const uint8_t KEY[16]   = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
static const uint8_t OTHER[16] = {16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1};

static Header hdr(uint8_t type, uint16_t src, uint16_t seq) {
  Header h; h.type = type; h.src = src; h.seq = seq; h.ts = 1766220000; h.flags = FLAG_JOURNEY;
  return h;
}

static Location loc() {
  Location l; l.lat1e7 = 95012345; l.lon1e7 = 792345678; l.spd_cms = 310; l.hdg_cdeg = 27000;
  l.batt_pc = 77; l.gw_hops = 0xFF;
  return l;
}

void test_sizes_match_plan() {
  TEST_ASSERT_EQUAL(30, POS_LEN);
  TEST_ASSERT_EQUAL(73, RELAY_LEN(3));
  TEST_ASSERT_EQUAL(115, RELAY_LEN(6));
  TEST_ASSERT_EQUAL(18, BEACON_LEN(0));
  TEST_ASSERT_EQUAL(50, BEACON_LEN(8));
  TEST_ASSERT_EQUAL(36, SOS_LEN);
  TEST_ASSERT_EQUAL(25, ACK_LEN);
  TEST_ASSERT_EQUAL(24, CANCEL_LEN);
}

void test_pos_roundtrip() {
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_pos(hdr(PKT_POS, 42, 7), loc(), buf);
  TEST_ASSERT_EQUAL(POS_LEN, n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(PKT_POS, f.hdr.type);
  TEST_ASSERT_EQUAL(42, f.hdr.src);
  TEST_ASSERT_EQUAL(7, f.hdr.seq);
  TEST_ASSERT_EQUAL_UINT32(1766220000, f.hdr.ts);
  TEST_ASSERT_EQUAL_INT32(95012345, f.loc.lat1e7);
  TEST_ASSERT_EQUAL_INT32(792345678, f.loc.lon1e7);
  TEST_ASSERT_EQUAL(77, f.loc.batt_pc);
}

void test_negative_coordinates_roundtrip() {
  uint8_t buf[MAX_FRAME_LEN];
  Location l = loc(); l.lat1e7 = -337000000; l.lon1e7 = -1512000000;
  const size_t n = encode_pos(hdr(PKT_POS, 1, 1), l, buf);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL_INT32(-337000000, f.loc.lat1e7);
  TEST_ASSERT_EQUAL_INT32(-1512000000, f.loc.lon1e7);
}

void test_relay_roundtrip() {
  RelayEntry e[3];
  for (int i = 0; i < 3; ++i) { e[i].src = 100 + i; e[i].seq = 10 + i; e[i].lat1e7 = i; e[i].lon1e7 = -i; e[i].age_4s = i; e[i].batt_pc = 50 + i; }
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_relay(hdr(PKT_RELAY, 9, 3), loc(), e, 3, buf);
  TEST_ASSERT_EQUAL(RELAY_LEN(3), n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(3, f.n_entries);
  TEST_ASSERT_EQUAL(102, f.entries[2].src);
  TEST_ASSERT_EQUAL(12, f.entries[2].seq);
  TEST_ASSERT_EQUAL_INT32(-2, f.entries[2].lon1e7);
  TEST_ASSERT_EQUAL(52, f.entries[2].batt_pc);
}

void test_relay_clips_to_six() {
  RelayEntry e[8] = {};
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_relay(hdr(PKT_RELAY, 9, 3), loc(), e, 8, buf);
  TEST_ASSERT_EQUAL(RELAY_LEN(6), n);
}

void test_beacon_roundtrip() {
  AckRef d[2] = {{5, 50}, {6, 60}};
  AckRef r[1] = {{7, 70}};
  uint8_t buf[MAX_FRAME_LEN];
  Header h = hdr(PKT_BEACON, 0xFFF0, 1); h.ttl = 1;
  const size_t n = encode_beacon(h, d, 2, r, 1, buf);
  TEST_ASSERT_EQUAL(BEACON_LEN(3), n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(2, f.n_direct);
  TEST_ASSERT_EQUAL(1, f.n_relayed);
  TEST_ASSERT_EQUAL(7, f.acks[2].src);
  TEST_ASSERT_EQUAL(70, f.acks[2].seq);
}

void test_pack_roundtrip() {
  constexpr uint32_t ts = 1766220007 - 1766220007 % (30 * 65536) + 30 * 7 + 17;     // seqs wrap between the oldest entry and ours
  Header h = hdr(PKT_PACK, 9, (uint16_t)(ts / 30));
  h.ts = ts;
  TEST_ASSERT_EQUAL(7, h.seq);
  RelayEntry e[7];
  for (int i = 0; i < 7; ++i) {
    const uint32_t age = 3 + i * 52;
    e[i].src = 100 + i * 9000; e[i].seq = (uint16_t)((ts - age) / 30); e[i].age_4s = age / 4;
    e[i].lat1e7 = 95012345 + (i - 3) * 1034567; e[i].lon1e7 = 792345678 - (i - 3) * 999999; e[i].batt_pc = i ? i * 9 : BATT_UNKNOWN;
    TEST_ASSERT_TRUE(fits_pack(h, loc(), e[i]));
  }
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_pack(h, loc(), e, 7, buf);
  TEST_ASSERT_EQUAL(71, n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(7, f.n_entries);
  TEST_ASSERT_EQUAL_INT32(loc().lat1e7, f.loc.lat1e7);
  TEST_ASSERT_EQUAL(loc().batt_pc / 7 * 7, f.loc.batt_pc);
  TEST_ASSERT_EQUAL(loc().gw_hops, f.loc.gw_hops);
  for (int i = 0; i < 7; ++i) {
    TEST_ASSERT_EQUAL(e[i].src, f.entries[i].src);
    TEST_ASSERT_EQUAL(e[i].seq, f.entries[i].seq);
    TEST_ASSERT_TRUE(f.entries[i].age_4s <= e[i].age_4s + 1 && f.entries[i].age_4s + 1 >= e[i].age_4s);
    const int32_t a = f.entries[i].lat1e7 - e[i].lat1e7, o = f.entries[i].lon1e7 - e[i].lon1e7;
    TEST_ASSERT_TRUE(a <= 800 && a >= -800 && o <= 800 && o >= -800);   // 9 m
    TEST_ASSERT_TRUE(i == 1 ? f.entries[i].batt_pc < 10 : f.entries[i].batt_pc == BATT_UNKNOWN);
  }
  e[0].seq = (uint16_t)(h.seq - 16);
  TEST_ASSERT_FALSE(fits_pack(h, loc(), e[0]));               // too old
  e[1].lat1e7 += 9000000;
  TEST_ASSERT_FALSE(fits_pack(h, loc(), e[1]));               // too far
  TEST_ASSERT_FALSE(fits_pack(h, Location(), e[2]));          // our own position isn't known, or private
  e[3].seq -= 4;
  TEST_ASSERT_FALSE(fits_pack(h, loc(), e[3]));               // its number isn't the time: an older boat
}

void test_have_roundtrip() {
  uint8_t bits[HAVE_BYTES] = {}, buf[MAX_FRAME_LEN];
  bits[1] = 0x10; bits[28] = 0x80;
  const size_t n = encode_have(hdr(PKT_HAVE, 0xFFF0, 58874), bits, buf);
  TEST_ASSERT_EQUAL(45, n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(58874, f.hdr.seq);
  TEST_ASSERT_EQUAL(0x10, f.have[1]);
  TEST_ASSERT_EQUAL(0x80, f.have[28]);
}

void test_crc_catches_corruption() {
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_pos(hdr(PKT_POS, 42, 7), loc(), buf);
  buf[20] ^= 0x01;
  Frame f;
  TEST_ASSERT_EQUAL(DecBadCrc, decode(buf, n, &f));
}

void test_rejects_wrong_version_and_length() {
  uint8_t buf[MAX_FRAME_LEN];
  size_t n = encode_pos(hdr(PKT_POS, 42, 7), loc(), buf);
  Frame f;
  TEST_ASSERT_EQUAL(DecBadLength, decode(buf, n - 1, &f));
  buf[1] = 0x02;
  TEST_ASSERT_EQUAL(DecBadMagic, decode(buf, n, &f));
}

void test_signature_survives_relay_hops() {
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_sos(KEY, hdr(PKT_SOS, 42, 3), loc(), 1, 99, buf);
  TEST_ASSERT_EQUAL(SOS_LEN, n);
  TEST_ASSERT_TRUE(verify_signature(KEY, buf, n));
  TEST_ASSERT_TRUE(bump_hops(buf, n));
  TEST_ASSERT_TRUE(bump_hops(buf, n));
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(2, f.hdr.hops);
  TEST_ASSERT_TRUE(verify_signature(KEY, buf, n));     // the May-branch bug: this failed
  TEST_ASSERT_FALSE(verify_signature(OTHER, buf, n));
}

void test_signature_catches_tampered_position() {
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = encode_sos(KEY, hdr(PKT_SOS, 42, 3), loc(), 1, 99, buf);
  buf[HDR_LEN] ^= 0x10;                                  // change latitude
  // fix the CRC so only the signature can catch it
  bump_hops(buf, n);
  TEST_ASSERT_FALSE(verify_signature(KEY, buf, n));
}

void test_ack_and_cancel_signed() {
  uint8_t buf[MAX_FRAME_LEN];
  size_t n = encode_ack(KEY, hdr(PKT_ACK, 0xFFF0, 1), 42, 3, SOS_RECEIVED, buf);
  TEST_ASSERT_EQUAL(ACK_LEN, n);
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(42, f.ack_src);
  TEST_ASSERT_EQUAL(3, f.ack_seq);
  TEST_ASSERT_TRUE(verify_signature(KEY, buf, n));
  n = encode_cancel(KEY, hdr(PKT_CANCEL, 42, 1), 3, 99, buf);
  TEST_ASSERT_EQUAL(CANCEL_LEN, n);
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(3, f.cancel_seq);
  TEST_ASSERT_TRUE(verify_signature(KEY, buf, n));
}

void test_bump_stops_at_ttl() {
  uint8_t buf[MAX_FRAME_LEN];
  Header h = hdr(PKT_SOS, 42, 3); h.ttl = 2;
  const size_t n = encode_sos(KEY, h, loc(), 1, 99, buf);
  TEST_ASSERT_TRUE(bump_hops(buf, n));
  TEST_ASSERT_TRUE(bump_hops(buf, n));
  TEST_ASSERT_FALSE(bump_hops(buf, n));
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(buf, n, &f));
  TEST_ASSERT_EQUAL(2, f.hdr.hops);
}

void test_seq_newer_wraps() {
  TEST_ASSERT_TRUE(seq_newer(2, 1));
  TEST_ASSERT_FALSE(seq_newer(1, 2));
  TEST_ASSERT_TRUE(seq_newer(0, 65535));
  TEST_ASSERT_FALSE(seq_newer(5, 5));
}

// 250 + 10 listings are 4 in eight bits, and four is what this frame has room for.
void test_beacon_counts_that_overflow_are_refused() {
  uint8_t b[BEACON_LEN(4)] = {PKT_MAGIC, PKT_VER, PKT_BEACON, 0, 0xF0, 0xFF, 1, 0, 0, 0, 0, 0, 0, 1, 250, 10};
  const uint16_t c = crc16_ccitt(b, sizeof b - 2);
  b[sizeof b - 2] = c & 0xFF; b[sizeof b - 1] = c >> 8;
  Frame f;
  TEST_ASSERT_EQUAL((int)DecBadLength, (int)decode(b, sizeof b, &f));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_beacon_counts_that_overflow_are_refused);
  RUN_TEST(test_sizes_match_plan);
  RUN_TEST(test_pos_roundtrip);
  RUN_TEST(test_negative_coordinates_roundtrip);
  RUN_TEST(test_relay_roundtrip);
  RUN_TEST(test_relay_clips_to_six);
  RUN_TEST(test_beacon_roundtrip);
  RUN_TEST(test_pack_roundtrip);
  RUN_TEST(test_have_roundtrip);
  RUN_TEST(test_crc_catches_corruption);
  RUN_TEST(test_rejects_wrong_version_and_length);
  RUN_TEST(test_signature_survives_relay_hops);
  RUN_TEST(test_signature_catches_tampered_position);
  RUN_TEST(test_ack_and_cancel_signed);
  RUN_TEST(test_bump_stops_at_ttl);
  RUN_TEST(test_seq_newer_wraps);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

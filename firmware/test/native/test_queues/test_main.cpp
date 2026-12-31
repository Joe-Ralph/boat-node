#include <unity.h>
#include "mesh/tx_queue.h"
#include "mesh/repeat_queue.h"
#include "mesh/codec.h"

static const uint8_t KEY[16] = {7};

static size_t sos(uint16_t src, uint16_t seq, uint8_t* buf, uint8_t ttl = MESH_TTL_DEFAULT) {
  Header h; h.type = PKT_SOS; h.src = src; h.seq = seq; h.ts = 1766220000; h.ttl = ttl;
  Location l;
  return encode_sos(KEY, h, l, 0, 0, buf);
}

void test_tx_priority_then_fifo() {
  TxQueue q;
  uint8_t a[1] = {1}, b[1] = {2}, c[1] = {3}, out[MAX_FRAME_LEN];
  q.push(PRIO_LOCATION, a, 1);
  q.push(PRIO_SOS, b, 1);
  q.push(PRIO_LOCATION, c, 1);
  q.peek(out); TEST_ASSERT_EQUAL(2, out[0]); q.pop();
  q.peek(out); TEST_ASSERT_EQUAL(1, out[0]); q.pop();
  q.peek(out); TEST_ASSERT_EQUAL(3, out[0]); q.pop();
  TEST_ASSERT_TRUE(q.empty());
}

void test_tx_full_sos_evicts_location() {
  TxQueue q;
  uint8_t x[1] = {0}, s[1] = {9}, out[MAX_FRAME_LEN];
  for (int i = 0; i < TxQueue::CAP; ++i) { x[0] = i; TEST_ASSERT_TRUE(q.push(PRIO_LOCATION, x, 1)); }
  TEST_ASSERT_TRUE(q.push(PRIO_SOS, s, 1));
  TEST_ASSERT_EQUAL(TxQueue::CAP, q.size());
  q.peek(out); TEST_ASSERT_EQUAL(9, out[0]);
  TEST_ASSERT_FALSE(q.push(PRIO_LOCATION, x, 1));    // full, nothing lower to evict
}

void test_repeat_sent_after_jitter_with_hop_bumped() {
  RepeatQueue r;
  uint8_t buf[MAX_FRAME_LEN], out[MAX_FRAME_LEN];
  const size_t n = sos(5, 1, buf);
  TEST_ASSERT_TRUE(r.schedule(buf, n, 5, 1, PKT_SOS, 1000, 100));
  TEST_ASSERT_EQUAL(0, r.poll(1050, out));
  TEST_ASSERT_EQUAL(n, r.poll(1100, out));
  Frame f;
  TEST_ASSERT_EQUAL(DecOk, decode(out, n, &f));
  TEST_ASSERT_EQUAL(1, f.hdr.hops);
  TEST_ASSERT_TRUE(verify_signature(KEY, out, n));
}

void test_repeat_suppressed_after_two_heard() {
  RepeatQueue r;
  uint8_t buf[MAX_FRAME_LEN], out[MAX_FRAME_LEN];
  const size_t n = sos(5, 1, buf);
  r.schedule(buf, n, 5, 1, PKT_SOS, 1000, 150);
  r.heard(5, 1, PKT_SOS);
  r.heard(5, 1, PKT_SOS);
  TEST_ASSERT_EQUAL(0, r.poll(2000, out));
  TEST_ASSERT_EQUAL(0, r.in_flight());
}

void test_repeat_refuses_past_ttl() {
  RepeatQueue r;
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = sos(5, 1, buf, 1);
  bump_hops(buf, n);                                   // already at hops == ttl
  TEST_ASSERT_FALSE(r.schedule(buf, n, 5, 1, PKT_SOS, 0, 10));
}

void test_repeat_not_queued_twice() {
  RepeatQueue r;
  uint8_t buf[MAX_FRAME_LEN];
  const size_t n = sos(5, 1, buf);
  TEST_ASSERT_TRUE(r.schedule(buf, n, 5, 1, PKT_SOS, 0, 100));
  TEST_ASSERT_FALSE(r.schedule(buf, n, 5, 1, PKT_SOS, 0, 100));
}

// Land's answer to one SOS drops the repeat of that call from both queues, and nothing else.
void test_answered_drops_only_that_call() {
  uint8_t a[MAX_FRAME_LEN], b[MAX_FRAME_LEN], c[MAX_FRAME_LEN], wide[MAX_FRAME_LEN], old[MAX_FRAME_LEN], out[MAX_FRAME_LEN];
  const size_t n = sos(5, 1, a);
  sos(5, 2, b); sos(6, 1, c); sos(5, 1, wide, MESH_TTL_MAX); sos(5, 1, old, 4);
  TxQueue q;
  uint8_t* const all[] = {a, b, c, wide, old};
  for (uint8_t* f : all) q.push(PRIO_REPEAT, f, n);
  q.push(PRIO_SOS, a, n);                              // our own call is not a repeat
  q.answered(5, 1);
  TEST_ASSERT_EQUAL(5, q.size());
  q.pop(); q.peek(out);
  TEST_ASSERT_EQUAL_MEMORY(b, out, n);
  RepeatQueue r;
  r.schedule(a, n, 5, 1, PKT_SOS, 0, 100); r.schedule(b, n, 5, 2, PKT_SOS, 0, 100); r.schedule(wide, n, 5, 3, PKT_SOS, 0, 100);
  r.answered(5, 1);
  TEST_ASSERT_EQUAL(2, r.in_flight());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_answered_drops_only_that_call);
  RUN_TEST(test_tx_priority_then_fifo);
  RUN_TEST(test_tx_full_sos_evicts_location);
  RUN_TEST(test_repeat_sent_after_jitter_with_hop_bumped);
  RUN_TEST(test_repeat_suppressed_after_two_heard);
  RUN_TEST(test_repeat_refuses_past_ttl);
  RUN_TEST(test_repeat_not_queued_twice);
  return UNITY_END();
}

void setUp() {}
void tearDown() {}

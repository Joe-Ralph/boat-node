#include "node/gateway_node.h"
#include <string.h>

namespace {
constexpr uint32_t ANSWER_AGAIN_MS = 4500;   // a call's repeats last about 4 s and can drown the first answer
constexpr uint32_t SOS_REACK_MS = 8000;
constexpr uint32_t BOAT_KEPT_MS = 10u * 60u * 1000u;
constexpr uint32_t KNOWS_FLEET_MS = 5u * 60u * 1000u;   // every boat has sent by then
}  // namespace

void GatewayNode::begin(uint16_t gw_src, KeyLookup keys, FrameSink sink, void* ctx, uint32_t now_ms) {
  src_ = gw_src; keys_ = keys; sink_ = sink; ctx_ = ctx;
  next_beacon_ms_ = now_ms + 1000;
  begin_ms_ = now_ms;
}

void GatewayNode::set_unix_time(uint32_t unix_s, uint32_t now_ms) {
  if (!unix_s) return;
  clock_.gps_second(unix_s, now_ms);
}

uint32_t GatewayNode::unix_now(uint32_t now_ms) const {
  return clock_.ok() ? (uint32_t)(clock_.utc(now_ms) / 1000) : 0;
}

void GatewayNode::note(uint16_t src, uint16_t seq, bool direct, uint32_t now_ms) {
  // Which locations of this block and the two before it have come. Older firmware counts its seqs from 1: not these.
  // One ahead is a boat that sent twice in a block.
  if (clock_.ok() && (uint16_t)((uint16_t)(clock_.utc(now_ms) / BLOCK_MS) + 1 - seq) <= 3) {
    Have& h = have_[seq % 3];
    if (h.seq != seq) { h = Have{}; h.seq = seq; }
    h.bits[src % HAVE_BITS / 8] |= 1 << (src % HAVE_BITS % 8);
  }
  Boat* b = nullptr;
  Boat* slot = nullptr;                    // a free row, else the one heard longest ago
  for (auto& x : boats_) {
    if (x.used && x.src == src) { b = &x; break; }
    if (!slot || (slot->used && (!x.used || (int32_t)(x.heard_ms - slot->heard_ms) < 0))) slot = &x;
  }
  if (!b) { b = slot; *b = Boat{}; b->used = true; b->src = src; b->seq = seq; b->fresh = true; }
  else if (seq_newer(seq, b->seq)) { b->seq = seq; b->fresh = true; }
  b->heard_ms = now_ms;
  if (direct) { b->direct = true; b->direct_ms = now_ms; } else b->carried = true;
}

uint16_t GatewayNode::boats_heard(uint32_t now_ms) const {
  uint16_t n = 0;
  for (const auto& b : boats_) if (b.used && now_ms - b.heard_ms <= BOAT_KEPT_MS) ++n;
  return n;
}

void GatewayNode::on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms) {
  Frame f;
  if (decode(buf, len, &f) != DecOk) return;
  if (is_gateway_addr(f.hdr.src)) return;               // another gateway's beacon / ack

  if (cycle_code_of(f.hdr.flags) > cycle_told_ && cycle_code_of(f.hdr.flags) <= CYCLE_CODE_MAX) cycle_told_ = cycle_code_of(f.hdr.flags);
  const bool first = !dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type);

  switch (f.hdr.type) {
    case PKT_POS:
      note(f.hdr.src, f.hdr.seq, f.hdr.hops == 0, now_ms);
      break;
    case PKT_PACK:
    case PKT_RELAY:
      note(f.hdr.src, f.hdr.seq, f.hdr.hops == 0, now_ms);
      for (uint8_t i = 0; i < f.n_entries; ++i) note(f.entries[i].src, f.entries[i].seq, false, now_ms);
      break;
    case PKT_SOS:
      answer_sos(f, buf, len, now_ms);
      break;
    default: break;
  }
  if (first && sink_) sink_(f, buf, len, snr_db, ctx_);
}

void GatewayNode::answer_sos(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms) {
  uint8_t key[16];
  if (!keys_ || !keys_(f.hdr.src, key, ctx_)) return;    // unknown boat: backend decides
  if (!verify_signature(key, buf, len)) { sos_bad_sig_++; return; }

  SosSeen* s = nullptr;
  for (auto& e : sos_) if (e.used && e.src == f.hdr.src && e.seq == f.hdr.seq) s = &e;
  if (s && now_ms - s->last_ack_ms < SOS_REACK_MS) return;
  if (!s) { s = &sos_[sos_head_]; sos_head_ = (sos_head_ + 1) % 8; *s = {f.hdr.src, f.hdr.seq, 0, true}; }
  s->last_ack_ms = now_ms;

  Header h;
  h.type = PKT_ACK; h.src = src_; h.seq = ++ack_seq_; h.ts = unix_now(now_ms);
  h.ttl = MESH_TTL_DEFAULT;
  uint8_t out[MAX_FRAME_LEN];
  const size_t n = encode_ack(key, h, f.hdr.src, f.hdr.seq, SOS_RECEIVED, out);
  txq_.push(PRIO_SOS, out, n);
  memcpy(again_, out, n);
  again_ms_ = now_ms + ANSWER_AGAIN_MS;
  again_due_ = true;
  sos_acked_++;
}

void GatewayNode::tick(uint32_t now_ms) {
  if (again_due_ && (int32_t)(now_ms - again_ms_) >= 0) {   // boats that have it already don't repeat it again
    again_due_ = false;
    txq_.push(PRIO_SOS, again_, sizeof again_);
  }
  if (clock_.ok()) {
    const int64_t utc = clock_.utc(now_ms);
    const int64_t block = utc / BLOCK_MS, in = utc % BLOCK_MS;
    if (block == last_block_ || in < (int64_t)BEACON_AT_MS || in >= (int64_t)LAND_WINDOW_MS) return;
    last_block_ = block;
  } else {
    if ((int32_t)(now_ms - next_beacon_ms_) < 0) return;
    next_beacon_ms_ = now_ms + BEACON_INTERVAL_MS;
  }
  send_beacon(now_ms);
}

void GatewayNode::send_beacon(uint32_t now_ms) {
  const uint16_t boats = boats_heard(now_ms);
  cycle_ = cycle_for(boats, cycle_);
  if (now_ms - begin_ms_ < KNOWS_FLEET_MS && cycle_told_ > cycle_) cycle_ = cycle_told_;

  AckRef direct[BEACON_MAX_ACKS], relayed[BEACON_MAX_ACKS];
  uint8_t nd = 0, nr = 0;
  // Direct listings first: they decide whether a boat counts as in range.
  for (int pass = 0; pass < 2; ++pass) {
    while (nd + nr < BEACON_MAX_ACKS) {
      Boat* best = nullptr;
      for (auto& b : boats_) {
        if (!b.used || (b.listed && b.listed_ms == now_ms)) continue;
        const bool is_direct = b.direct && now_ms - b.direct_ms <= BOAT_KEPT_MS / 2;
        if (is_direct != (pass == 0)) continue;
        if (pass == 1 && (!b.carried || !b.fresh || now_ms - b.heard_ms > BOAT_KEPT_MS / 2)) continue;
        if (!best || (best->listed && (!b.listed || (int32_t)(b.listed_ms - best->listed_ms) < 0))) best = &b;
      }
      if (!best) break;
      best->listed = true; best->listed_ms = now_ms; best->fresh = false;
      if (pass == 0) direct[nd++] = {best->src, best->seq}; else relayed[nr++] = {best->src, best->seq};
    }
  }

  Header h;
  h.type = PKT_BEACON; h.src = src_; h.seq = ++beacon_seq_; h.ts = unix_now(now_ms);
  h.ttl = 1;                                            // beacons are never repeated
  h.flags = clock_.ok() && boats ? cycle_flags(cycle_) : 0;      // no clock, no slots; nobody heard yet: boats keep the cycle they have
  uint8_t out[MAX_FRAME_LEN];
  const size_t n = encode_beacon(h, direct, nd, relayed, nr, out);
  txq_.push(PRIO_CONTROL, out, n);

  if (!clock_.ok()) return;
  h.type = PKT_HAVE; h.seq = (uint16_t)(clock_.utc(now_ms) / BLOCK_MS - 1);
  const Have& last = have_[h.seq % 3];
  const Have none;
  Have say = last.seq == h.seq ? last : none;
  // Two boats can share a bit: it has to be true of both. A boat sends in
  // every 2nd, 4th or 8th block, so its last number tells if one is due.
  if (last.seq == h.seq)
    for (const auto& b : boats_) {
      const uint16_t since = h.seq - b.seq;
      if (b.used && since >= 1 && since <= 40 && since % (2u << (cycle_ - 1)) == 0) say.bits[b.src % HAVE_BITS / 8] &= ~(1 << (b.src % HAVE_BITS % 8));
    }
  const size_t m = encode_have(h, say.bits, out);
  txq_.push(PRIO_CONTROL, out, m);
}

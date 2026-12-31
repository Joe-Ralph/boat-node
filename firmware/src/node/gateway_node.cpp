#include "node/gateway_node.h"
#include <string.h>

namespace {
constexpr uint32_t ANSWER_AGAIN_MS = 4500;   // a call's repeats last about 4 s and can drown the first answer
constexpr uint32_t SOS_REACK_MS = 8000;
constexpr uint32_t SOS_SAME_CALL_MS = 30000;   // the very same frame: the caller only makes sure that someone hears it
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
  Boat* b = nullptr;
  Boat* slot = nullptr;                    // a free row, else the one heard longest ago
  for (auto& x : boats_) {
    if (x.used && x.src == src) { b = &x; break; }
    if (!slot || (slot->used && (!x.used || (int32_t)(x.heard_ms - slot->heard_ms) < 0))) slot = &x;
  }
  if (!b) { b = slot; *b = Boat{}; b->used = true; b->src = src; b->seq = seq; b->fresh = true; b->seq_ms = now_ms; }
  // Nothing newer for minutes: a boat that numbered from 1 until it knew the time.
  else if (seq_newer(seq, b->seq) || (seq != b->seq && now_ms - b->seq_ms > 240000)) { b->seq = seq; b->fresh = true; b->seq_ms = now_ms; }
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
  if (is_gateway_addr(f.hdr.src)) {                     // another gateway's beacon / ack
    if (f.hdr.type == PKT_BEACON || f.hdr.type == PKT_HAVE) turn_ms_[turn_of(f.hdr.src)] = now_ms ? now_ms : 1;
    return;
  }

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
  if (s && now_ms - s->last_ack_ms < (s->ts == f.hdr.ts && f.hdr.ts ? SOS_SAME_CALL_MS : SOS_REACK_MS)) return;
  if (!s) { s = &sos_[sos_head_]; sos_head_ = (sos_head_ + 1) % 8; *s = {f.hdr.src, f.hdr.seq, 0, true, 0}; }
  s->last_ack_ms = now_ms;
  s->ts = f.hdr.ts;

  Header h;
  h.type = PKT_ACK; h.src = src_; h.seq = ++ack_seq_; h.ts = unix_now(now_ms);
  h.ttl = f.hdr.ttl > MESH_TTL_DEFAULT ? f.hdr.ttl : MESH_TTL_DEFAULT;     // as far as the call was allowed to come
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
    // In this gateway's turn, and early enough to end in it.
    const uint8_t turn = turn_of(src_);
    if (block == last_block_ || in < (int64_t)beacon_at_ms(turn) || in >= (int64_t)(turn_end_ms(turn) - (turn ? 400 : 0))) return;
    last_block_ = block;
  } else {
    if ((int32_t)(now_ms - next_beacon_ms_) < 0) return;
    next_beacon_ms_ = now_ms + BEACON_INTERVAL_MS;
  }
  send_beacon(now_ms);
}

void GatewayNode::send_beacon(uint32_t now_ms) {
  const uint16_t boats = boats_heard(now_ms);
  uint8_t turns = 0;
  for (uint8_t t = 1; t < LAND_TURNS; ++t) turns += t == turn_of(src_) || (turn_ms_[t] && now_ms - turn_ms_[t] <= TURN_KEPT_MS);
  cycle_ = cycle_for(boats, cycle_, turns);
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
  if (offline_) h.flags |= FLAG_LAND_OFFLINE;
  uint8_t out[MAX_FRAME_LEN];
  const size_t n = encode_beacon(h, direct, nd, relayed, nr, out);
  txq_.push(PRIO_CONTROL, out, n);

  if (!clock_.ok()) return;
  h.type = PKT_HAVE;
  // At the end of a block that block's boats have all sent. At its start the one before is the last.
  h.seq = (uint16_t)(clock_.utc(now_ms) / BLOCK_MS - (turn_of(src_) ? 0 : 1));
  // Whose location of the last cycle is here? Two boats can share a bit: it has
  // to be true of both. (Older firmware counts its seqs from 1: never here, and not waited for.)
  uint8_t have[HAVE_BYTES] = {};
  for (int missing = 0; missing < 2; ++missing)
    for (const auto& b : boats_) {
      const int16_t since = (int16_t)(h.seq - b.seq);
      if (!b.used || since < -1 || since > 40 || (since >= cycle_blocks(cycle_)) != (missing == 1)) continue;
      const uint8_t bit = 1 << (b.src % HAVE_BITS % 8);
      if (missing) have[b.src % HAVE_BITS / 8] &= ~bit; else have[b.src % HAVE_BITS / 8] |= bit;
    }
  const size_t m = encode_have(h, have, out);
  txq_.push(PRIO_CONTROL, out, m);
}

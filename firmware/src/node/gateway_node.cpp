#include "node/gateway_node.h"

namespace { constexpr uint32_t SOS_REACK_MS = 20000; }

void GatewayNode::begin(uint16_t gw_src, KeyLookup keys, FrameSink sink, void* ctx, uint32_t now_ms) {
  src_ = gw_src; keys_ = keys; sink_ = sink; ctx_ = ctx;
  next_beacon_ms_ = now_ms + 1000;
}

void GatewayNode::set_unix_time(uint32_t unix_s, uint32_t now_ms) {
  if (!unix_s) return;
  unix_base_ = unix_s; unix_at_ms_ = now_ms; have_time_ = true;
}

uint32_t GatewayNode::unix_now(uint32_t now_ms) const {
  return have_time_ ? unix_base_ + (now_ms - unix_at_ms_) / 1000 : 0;
}

void GatewayNode::note(uint16_t src, uint16_t seq, bool direct) {
  for (auto& p : pending_) {
    if (p.used && p.src == src && p.seq == seq) { p.direct = p.direct || direct; return; }
  }
  Pending* slot = nullptr;
  for (auto& p : pending_) if (!p.used) { slot = &p; break; }
  if (!slot) {   // full: drop the most-announced / oldest entry
    slot = &pending_[0];
    for (auto& p : pending_) if (p.announced > slot->announced) slot = &p;
  }
  *slot = {src, seq, 0, direct, true};
}

void GatewayNode::on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms) {
  Frame f;
  if (decode(buf, len, &f) != DecOk) return;
  if (is_gateway_addr(f.hdr.src)) return;               // another gateway's beacon / ack

  const bool first = !dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type);

  switch (f.hdr.type) {
    case PKT_POS:
      note(f.hdr.src, f.hdr.seq, f.hdr.hops == 0);
      break;
    case PKT_RELAY:
      note(f.hdr.src, f.hdr.seq, f.hdr.hops == 0);
      for (uint8_t i = 0; i < f.n_entries; ++i) note(f.entries[i].src, f.entries[i].seq, false);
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
  sos_acked_++;
}

void GatewayNode::tick(uint32_t now_ms) {
  if ((int32_t)(now_ms - next_beacon_ms_) < 0) return;
  next_beacon_ms_ = now_ms + BEACON_INTERVAL_MS;

  AckRef direct[BEACON_MAX_ACKS], relayed[BEACON_MAX_ACKS];
  uint8_t nd = 0, nr = 0;
  // Direct listings first: they decide whether a boat counts as in range.
  for (int pass = 0; pass < 2; ++pass) {
    for (auto& p : pending_) {
      if (!p.used || p.direct != (pass == 0) || nd + nr >= BEACON_MAX_ACKS) continue;
      if (p.direct) direct[nd++] = {p.src, p.seq}; else relayed[nr++] = {p.src, p.seq};
      if (++p.announced >= 2) p.used = false;
    }
  }

  Header h;
  h.type = PKT_BEACON; h.src = src_; h.seq = ++beacon_seq_; h.ts = unix_now(now_ms);
  h.ttl = 1;                                            // beacons are never repeated
  uint8_t out[MAX_FRAME_LEN];
  const size_t n = encode_beacon(h, direct, nd, relayed, nr, out);
  txq_.push(PRIO_CONTROL, out, n);
}

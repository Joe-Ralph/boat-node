#include "node/boat_node.h"
#include <string.h>

void BoatNode::begin(const BoatConfig& cfg, uint32_t now_ms) {
  cfg_ = cfg;
  sos_.seed_from_nvs(cfg.last_sos_seq);
  rng_ = 0x9E3779B9u ^ ((uint32_t)cfg.src << 16) ^ now_ms ^ cfg.key[0] ^ (cfg.key[1] << 8);
  if (rng_ == 0) rng_ = 1;
  // First location soon after boot, spread out so boats powered together don't collide.
  next_loc_ms_ = now_ms + rand_range(2000, 10000);
}

uint32_t BoatNode::rand_range(uint32_t lo, uint32_t hi) {
  rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;   // xorshift32
  return hi <= lo ? lo : lo + rng_ % (hi - lo + 1);
}

uint32_t BoatNode::unix_now(uint32_t now_ms) const {
  if (!have_time_) return 0;
  return unix_base_ + (now_ms - unix_at_ms_) / 1000;
}

void BoatNode::set_unix_time(uint32_t unix_s, uint32_t now_ms) {
  if (unix_s == 0) return;
  unix_base_ = unix_s; unix_at_ms_ = now_ms; have_time_ = true; time_from_gps_ = true;
}

void BoatNode::set_fix(bool valid, int32_t lat, int32_t lon, uint16_t spd, uint16_t hdg) {
  fix_ = valid;
  if (!valid) return;                 // keep last good position; flags say no fix
  loc_.lat1e7 = lat; loc_.lon1e7 = lon; loc_.spd_cms = spd; loc_.hdg_cdeg = hdg;
}

void BoatNode::set_battery(uint8_t pct) {
  loc_.batt_pc = pct;
  if (pct != BATT_UNKNOWN) sos_.battery_check(pct);
}

Header BoatNode::header(uint8_t type, uint16_t seq, uint8_t flags, uint32_t now_ms) const {
  Header h;
  h.type = type; h.src = cfg_.src; h.seq = seq; h.flags = flags;
  h.ts = unix_now(now_ms); h.hops = 0; h.ttl = MESH_TTL_DEFAULT;
  return h;
}

// ---------------------------------------------------------------------------
// SOS
// ---------------------------------------------------------------------------
void BoatNode::trigger_sos(uint8_t reason, uint16_t user_id, uint32_t now_ms) {
  sos_.trigger(now_ms, reason, user_id);
  tick(now_ms);                       // send now, not on the next loop
}

void BoatNode::cancel_sos(uint32_t now_ms) {
  sos_.user_cancel();
  tick(now_ms);
}

// ---------------------------------------------------------------------------
// Receive path
// ---------------------------------------------------------------------------
void BoatNode::on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms) {
  Frame f;
  if (decode(buf, len, &f) != DecOk) { stats_.rx_bad++; return; }
  if (f.hdr.src == cfg_.src) return;                  // our own frame repeated back
  stats_.rx_ok++;

  // Learn the time from land if GPS hasn't given it yet.
  if (f.hdr.type == PKT_BEACON && !time_from_gps_ && f.hdr.ts != 0) {
    unix_base_ = f.hdr.ts; unix_at_ms_ = now_ms; have_time_ = true;
  }

  switch (f.hdr.type) {
    case PKT_BEACON: handle_beacon(f, snr_db, now_ms); break;
    case PKT_POS:    handle_location(f, now_ms); break;
    case PKT_RELAY:  handle_relay(f, now_ms); break;
    case PKT_SOS:
    case PKT_ACK:
    case PKT_CANCEL: handle_signed(f, buf, len, now_ms); break;
  }
}

void BoatNode::handle_beacon(const Frame& f, float snr_db, uint32_t now_ms) {
  uint16_t direct_self[BEACON_MAX_ACKS], relayed_self[BEACON_MAX_ACKS];
  uint8_t nd = 0, nr = 0;
  for (uint8_t i = 0; i < f.n_direct + f.n_relayed; ++i) {
    const AckRef& a = f.acks[i];
    const bool direct = i < f.n_direct;
    if (a.src == cfg_.src) {
      if (direct) direct_self[nd++] = a.seq; else relayed_self[nr++] = a.seq;
    } else {
      relays_.on_gateway_ack(a.src, a.seq);
    }
  }
  link_.on_beacon(now_ms, snr_db, f.hdr.hops == 0, direct_self, nd, relayed_self, nr);
}

void BoatNode::handle_location(const Frame& f, uint32_t now_ms) {
  if (dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type)) { stats_.rx_dup++; return; }
  if (f.hdr.flags & FLAG_RELAY_REQ) {
    // Keep it even while we're out of range: we may be back in range before it's stale.
    relays_.upsert(f.hdr.src, f.hdr.seq, f.loc, now_ms);
  }
}

void BoatNode::handle_relay(const Frame& f, uint32_t now_ms) {
  if (dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type)) { stats_.rx_dup++; return; }
  for (uint8_t i = 0; i < f.n_entries; ++i) {
    const RelayEntry& e = f.entries[i];
    if (e.src == cfg_.src) {
      // A neighbour is carrying our location to land: that's our receipt.
      link_.on_relay_receipt(now_ms);
    } else {
      // Someone else already carried it; don't spend airtime carrying it again.
      relays_.on_overheard(e.src, e.seq);
    }
  }
}

void BoatNode::handle_signed(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms) {
  const uint8_t type = f.hdr.type;

  // Land's answer to OUR SOS: check the signature with our own key.
  if (type == PKT_ACK && f.ack_src == cfg_.src) {
    if (!dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, type) &&
        verify_signature(cfg_.key, buf, len)) {
      sos_.on_ack(f.ack_seq, f.status);
    }
    return;
  }

  if (dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, type)) {
    stats_.rx_dup++;
    repeats_.heard(f.hdr.src, f.hdr.seq, type);     // counts towards staying quiet
    return;
  }

  // Someone else's SOS / ACK / CANCEL: repeat it once, after a short random wait.
  // Relays never check signatures (they don't have the key); land does.
  const uint32_t jitter = (type == PKT_SOS)
      ? rand_range(JITTER_SOS_MIN_MS, JITTER_SOS_MAX_MS)
      : rand_range(JITTER_ACK_MIN_MS, JITTER_ACK_MAX_MS);
  repeats_.schedule(buf, len, f.hdr.src, f.hdr.seq, type, now_ms, jitter);
}

// ---------------------------------------------------------------------------
// Timers / transmit path
// ---------------------------------------------------------------------------
void BoatNode::schedule_next_location(uint32_t now_ms) {
  const uint32_t lo = cfg_.pos_interval_ms > cfg_.pos_jitter_ms ? cfg_.pos_interval_ms - cfg_.pos_jitter_ms : 1000;
  next_loc_ms_ = now_ms + rand_range(lo, cfg_.pos_interval_ms + cfg_.pos_jitter_ms);
  early_armed_ = false;
}

void BoatNode::send_location(uint32_t now_ms) {
  const bool in_range = link_.in_range(now_ms);
  uint8_t flags = 0;
  if (in_range) flags |= FLAG_IN_RANGE;
  if (fix_) flags |= FLAG_GPS_FIX;
  if (loc_.batt_pc != BATT_UNKNOWN && loc_.batt_pc < LOW_BATT_THRESHOLD_PC) flags |= FLAG_LOW_BATT;

  // Privacy: our own position only goes out during a journey.
  Location own = loc_;
  own.gw_hops = in_range ? 0 : 0xFF;
  if (journey_) flags |= FLAG_JOURNEY;
  else { own.lat1e7 = 0; own.lon1e7 = 0; own.spd_cms = 0; own.hdg_cdeg = 0; flags &= ~FLAG_GPS_FIX; }

  uint8_t buf[MAX_FRAME_LEN];
  size_t len = 0;

  if (in_range) {
    RelayEntry entries[RELAY_MAX_ENTRIES];
    const uint8_t n = relays_.pick(now_ms, entries, RELAY_MAX_ENTRIES);
    if (n == 0 && !journey_) return;                   // nothing to say
    const uint16_t seq = ++loc_seq_;
    const Header h = header(n ? PKT_RELAY : PKT_POS, seq, flags, now_ms);
    len = n ? encode_relay(h, own, entries, n, buf) : encode_pos(h, own, buf);
    dedup_.seen_then_insert(cfg_.src, seq, h.type);
    link_.on_own_send(seq, now_ms);
    if (n) { stats_.tx_relay++; stats_.relayed_entries += n; } else stats_.tx_pos++;
  } else {
    // Not on a journey: our position stays private. If land's beacon is clear,
    // still send an empty "I'm here" so land can list us and we can start
    // carrying neighbours. Otherwise stay quiet.
    if (!journey_ && !link_.beacon_ok(now_ms)) return;
    const uint16_t seq = ++loc_seq_;
    const Header h = header(PKT_POS, seq, journey_ ? (flags | FLAG_RELAY_REQ) : flags, now_ms);
    len = encode_pos(h, own, buf);
    dedup_.seen_then_insert(cfg_.src, seq, PKT_POS);
    link_.on_own_send(seq, now_ms);                    // land may hear it directly and list it
    stats_.tx_pos++;
  }
  txq_.push(PRIO_LOCATION, buf, len);
  last_loc_tx_ms_ = now_ms;
}

void BoatNode::tick(uint32_t now_ms) {
  sos_.tick(now_ms);
  uint8_t buf[MAX_FRAME_LEN];

  // Own SOS: now, then 30 s, 1, 2, 5 min, every 5 min until answered/cancelled.
  if (sos_.phase() == SosPhase::ACTIVE && sos_.next_retry_ms_from_now(now_ms) == 0) {
    const Header h = header(PKT_SOS, sos_.seq(), journey_ ? FLAG_JOURNEY : 0, now_ms);
    const size_t len = encode_sos(cfg_.key, h, loc_, sos_.reason(), sos_.user_id(), buf);
    dedup_.seen_then_insert(cfg_.src, h.seq, PKT_SOS);
    txq_.push(PRIO_SOS, buf, len);
    sos_.note_tx(now_ms);
    stats_.tx_sos++;
  }

  // SOS just cancelled (button, app, or battery under 10%): tell everyone once.
  if (sos_.phase() == SosPhase::CANCELED && last_sos_phase_ != SosPhase::CANCELED) {
    const Header h = header(PKT_CANCEL, ++ctl_seq_, 0, now_ms);
    const size_t len = encode_cancel(cfg_.key, h, sos_.seq(), sos_.user_id(), buf);
    dedup_.seen_then_insert(cfg_.src, h.seq, PKT_CANCEL);
    txq_.push(PRIO_CONTROL, buf, len);
    stats_.tx_cancel++;
  }
  last_sos_phase_ = sos_.phase();

  // Repeats for others.
  for (size_t len; (len = repeats_.poll(now_ms, buf)) != 0;) {
    txq_.push(PRIO_REPEAT, buf, len);
    stats_.tx_repeat++;
  }

  // In range with a queue of neighbours waiting: send early (after a random wait).
  if (!early_armed_ && link_.in_range(now_ms) &&
      relays_.pending(now_ms) >= RELAY_EARLY_SEND_AT &&
      now_ms - last_loc_tx_ms_ >= RELAY_EARLY_MIN_GAP_MS) {
    const uint32_t at = now_ms + rand_range(500, 2000);
    if (at < next_loc_ms_) next_loc_ms_ = at;
    early_armed_ = true;
  }

  if ((int32_t)(now_ms - next_loc_ms_) >= 0) {
    schedule_next_location(now_ms);
    send_location(now_ms);
  }
}

LedPattern BoatNode::led(uint32_t now_ms) const {
  if (sos_.phase() == SosPhase::ACTIVE) return LedPattern::SOS_ACTIVE;
  if (sos_.phase() == SosPhase::ACKED)  return LedPattern::SOS_ACKED;
  switch (link_.phase(now_ms)) {
    case LinkPhase::IN_RANGE: return LedPattern::IN_RANGE;
    case LinkPhase::RELAYED:  return LedPattern::RELAYED;
    default:                  return LedPattern::ISOLATED;
  }
}

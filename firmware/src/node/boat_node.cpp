#include <algorithm>
#include "node/boat_node.h"
#include <string.h>

void BoatNode::begin(const BoatConfig& cfg, uint32_t now_ms) {
  cfg_ = cfg;
  sos_.seed_from_nvs(cfg.last_sos_seq);
  rng_ = 0x9E3779B9u ^ ((uint32_t)cfg.src << 16) ^ now_ms ^ cfg.key[0] ^ (cfg.key[1] << 8);
  if (rng_ == 0) rng_ = 1;
  relays_.begin(cfg.src);
  slot_ = cfg.src % cycle_slots(cycle_);
  slot_since_ms_ = now_ms;
  // GPS gives the time within a minute as a rule. Without it: at random, spread out so boats powered together don't collide.
  next_loc_ms_ = now_ms + rand_range(60000, 90000);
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
  clock_.gps_second(unix_s, now_ms);
}

void BoatNode::set_fix(bool valid, int32_t lat, int32_t lon, uint16_t spd, uint16_t hdg) {
  fix_ = valid;
  if (!valid) return;                 // keep last good position; flags say no fix
  loc_.lat1e7 = lat; loc_.lon1e7 = lon; loc_.spd_cms = spd; loc_.hdg_cdeg = hdg;
}

void BoatNode::set_battery(uint8_t pct) {
  loc_.batt_pc = pct;
  if (pct != BATT_UNKNOWN) sos_.battery_check(pct);
  // The reading dips while the radio sends: once low, it takes a real charge to clear.
  batt_low_ = pct != BATT_UNKNOWN && pct < (batt_low_ ? LIGHT_BATT_OK_PC : LIGHT_BATT_LOW_PC);
}

void BoatNode::set_journey(bool active) {
  if (!active) proof_.forget();       // from here on nobody is told where we are
  journey_ = active;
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
  if (f.hdr.src == cfg_.src) {                        // our own frame repeated back
    // Ours to the last byte but the hop count, signature included: someone passed our call on.
    if (f.hdr.type == PKT_SOS && f.hdr.hops > 0 && memcmp(buf, sos_frame_, OFF_HOPS) == 0 &&
        memcmp(buf + HDR_LEN, sos_frame_ + HDR_LEN, SOS_LEN - HDR_LEN - 2) == 0) sos_.heard_repeat();
    return;
  }
  // Land speaks for itself, from an address no boat can have.
  if ((f.hdr.type == PKT_BEACON || f.hdr.type == PKT_HAVE) && (!is_gateway_addr(f.hdr.src) || f.hdr.hops != 0)) { stats_.rx_bad++; return; }
  stats_.rx_ok++;

  // Learn the time from land if GPS hasn't given it yet.
  if (f.hdr.type == PKT_BEACON && !time_from_gps_ && f.hdr.ts != 0) {
    unix_base_ = f.hdr.ts; unix_at_ms_ = now_ms; have_time_ = true;
  }

  switch (f.hdr.type) {
    case PKT_BEACON: handle_beacon(f, len, snr_db, now_ms); break;
    case PKT_HAVE:
      if (is_gateway_addr(f.hdr.src)) link_.on_gateway_heard(now_ms, f.hdr.src);
      if (!cycle_code_of(f.hdr.flags) || cycle_code_of(f.hdr.flags) > CYCLE_CODE_MAX) break;
      relays_.on_have(f.hdr.seq, cycle_blocks(cycle_code_of(f.hdr.flags)), f.have, f.hdr.src, f.hdr.flags & FLAG_LAND_OFFLINE);
      if (seq_seeded_ && (uint16_t)(f.hdr.seq - loc_seq_) < cycle_blocks(cycle_code_of(f.hdr.flags)) && f.have[cfg_.src % HAVE_BITS / 8] >> (cfg_.src % HAVE_BITS % 8) & 1) link_.on_relay_receipt(now_ms);
      // For the light: only while the bit can be nobody else's, and only from a Pi that passes on what it has.
      if (cfg_.src < HAVE_BITS && !high_ids_ && !(f.hdr.flags & FLAG_LAND_OFFLINE) && f.have[cfg_.src / 8] >> (cfg_.src % 8) & 1)
        proof_.land_has_one_of(f.hdr.seq, cycle_blocks(cycle_code_of(f.hdr.flags)));
      break;
    case PKT_POS:    note_boat(f, len, snr_db, now_ms); handle_location(f, now_ms); break;
    case PKT_PACK:
    case PKT_RELAY:  note_boat(f, len, snr_db, now_ms); handle_relay(f, now_ms); break;
    case PKT_SOS:
    case PKT_ACK:
    case PKT_CANCEL: handle_signed(f, buf, len, now_ms); break;
  }
}

// ---------------------------------------------------------------------------
// How far from land we and others are
// ---------------------------------------------------------------------------

// Steps to land: 0 in range, 1 next to a boat that is, and so on. 0xFF: no way known.
uint8_t BoatNode::gw_hops(uint32_t now_ms) const {
  if (link_.in_range(now_ms)) return 0;
  // Heard twice in three cycles: one lucky frame from a tall boat far off, on top of a wave, is no way to land.
  for (uint8_t h = 0; h < MAX_STEPS; ++h)
    if (hop_heard_[h] >= 2 && now_ms - hop_before_ms_[h] <= 3 * cycle_ms(cycle_)) return h + 1;
  return 0xFF;
}

// Who carries for whom: a boat takes locations from boats with a higher rank.
// 0 = in range with margin, 1 = in range but weak, 2.. = one step out and more.
uint8_t BoatNode::rank(uint32_t now_ms) const {
  if (link_.in_range(now_ms)) return link_.strong(now_ms) ? 0 : 1;
  const uint8_t h = gw_hops(now_ms);
  return h == 0xFF ? RANK_NO_WAY : 1 + h;
}

namespace {
uint8_t rank_of(const Frame& f) {
  if (f.hdr.flags & FLAG_IN_RANGE) return f.hdr.flags & FLAG_RELAY_REQ ? 1 : 0;
  return f.loc.gw_hops >= 1 && f.loc.gw_hops <= MAX_STEPS ? 1 + f.loc.gw_hops : RANK_NO_WAY - 1;
}
}  // namespace

void BoatNode::note_boat(const Frame& f, size_t len, float snr_db, uint32_t now_ms) {
  note_id(f.hdr.src, now_ms);
  for (uint8_t i = 0; i < f.n_entries; ++i) note_id(f.entries[i].src, now_ms);
  const uint8_t their_rank = rank_of(f);
  const uint8_t hops = f.hdr.flags & FLAG_IN_RANGE ? 0 : f.loc.gw_hops;
  if (hops < MAX_STEPS && snr_db >= BEACON_SNR_MIN_DB) {
    hop_before_ms_[hops] = hop_heard_ms_[hops]; hop_heard_ms_[hops] = now_ms;
    if (hop_heard_[hops] < 2) ++hop_heard_[hops];
  }

  // The cycle length travels outwards from land.
  const uint8_t code = cycle_code_of(f.hdr.flags);
  if (code && code != cycle_ &&
      (cycle_heard_ms_ == 0 || (their_rank < rank(now_ms) && !link_.beacon_ok(now_ms)))) set_cycle(code, false, now_ms);
  else if (code == cycle_) cycle_heard_ms_ = now_ms | 1;

  if (!clock_.ok()) return;
  // Which slot did it use? A little is added so a boat whose clock runs ahead still counts for its own.
  const int64_t start = clock_.utc(now_ms) - airtime_ms(len) + 60;
  const int slot = slot_at((uint32_t)(start % cycle_ms(cycle_)));
  if (slot < 0) return;
  map_.heard((uint16_t)slot, f.hdr.src, now_ms);
  // Boats we only hear of are most likely in the slots their ids give them.
  for (uint8_t i = 0; i < f.n_entries; ++i) map_.heard(f.entries[i].src % cycle_slots(cycle_), f.entries[i].src, now_ms);
  if (slot == slot_) {
    // Someone else in our slot. Once can be chance (a second try, an older boat); twice is a clash.
    if (clash_src_ == f.hdr.src) move_slot(now_ms);
    else clash_src_ = f.hdr.src;
  }
}

void BoatNode::set_cycle(uint8_t code, bool from_land, uint32_t now_ms) {
  cycle_from_land_ = from_land;
  cycle_heard_ms_ = now_ms | 1;
  if (code == cycle_ || code > CYCLE_CODE_MAX) return;
  cycle_ = code;
  slot_ = cfg_.src % cycle_slots(cycle_);
  slot_since_ms_ = now_ms;
  clash_src_ = 0;
  map_.clear();
  next_slot_utc_ = 0;
}

void BoatNode::handle_beacon(const Frame& f, size_t len, float snr_db, uint32_t now_ms) {
  bool direct_self = false, relayed_self = false;
  for (uint8_t i = 0; i < f.n_direct + f.n_relayed; ++i) {
    const AckRef& a = f.acks[i];
    if (a.src != cfg_.src) note_id(a.src, now_ms);
    if (a.src == cfg_.src) {
      (i < f.n_direct ? direct_self : relayed_self) = true;
      if (!(f.hdr.flags & FLAG_LAND_OFFLINE)) proof_.land_has(a.seq);
    } else {
      if (!(f.hdr.flags & FLAG_LAND_OFFLINE)) relays_.on_gateway_ack(a.src, a.seq, f.hdr.src);
      map_.heard(a.src % cycle_slots(cycle_), a.src, now_ms);
    }
  }

  // A cycle length in the flags also says that this land keeps to the slot clock.
  const uint8_t code = cycle_code_of(f.hdr.flags) <= CYCLE_CODE_MAX ? cycle_code_of(f.hdr.flags) : 0;
  link_.on_beacon(now_ms, f.hdr.src, snr_db, f.hdr.hops == 0, direct_self, relayed_self, code);
  if (!code) return;
  if (f.hdr.ts) clock_.beacon(f.hdr.ts, len, now_ms);
  set_cycle(link_.cycle(now_ms), true, now_ms);
}

void BoatNode::handle_location(const Frame& f, uint32_t now_ms) {
  if (dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type)) { stats_.rx_dup++; return; }
  keep(f, now_ms);
}

// A boat's own location, in a POS or at the start of a RELAY frame.
void BoatNode::keep(const Frame& f, uint32_t now_ms) {
  if (!(f.hdr.flags & FLAG_JOURNEY) || (f.loc.lat1e7 == 0 && f.loc.lon1e7 == 0)) return;     // nothing to tell land, or no fix yet
  const uint8_t mine = rank(now_ms), theirs = rank_of(f);
  if ((f.hdr.flags & FLAG_RELAY_REQ) && mine < theirs) relays_.upsert(f.hdr.src, f.hdr.seq, f.loc, now_ms, 0, theirs == 1);
  // As many steps out as we are: boats differ in how high their antennas are and what stands beside them, so of
  // two with the same count one often gets through where the other doesn't. And the frames out there have room.
  else if ((f.hdr.flags & FLAG_RELAY_REQ) && mine >= 2 && mine == theirs) relays_.upsert(f.hdr.src, f.hdr.seq, f.loc, now_ms);
  else if (mine <= 1 && theirs <= 1) relays_.upsert(f.hdr.src, f.hdr.seq, f.loc, now_ms, 0, RELAY_MAX_COPIES);
}

void BoatNode::handle_relay(const Frame& f, uint32_t now_ms) {
  if (dedup_.seen_then_insert(f.hdr.src, f.hdr.seq, f.hdr.type)) { stats_.rx_dup++; return; }
  // A carrier that asks to be carried itself isn't sure to reach land: take over what it has. From one as far out
  // as we are only what fits after the rest.
  const uint8_t mine = rank(now_ms), theirs = rank_of(f);
  const bool take = (f.hdr.flags & FLAG_RELAY_REQ) && (mine < theirs || (mine == theirs && mine >= 2));
  keep(f, now_ms);
  for (uint8_t i = 0; i < f.n_entries; ++i) {
    const RelayEntry& e = f.entries[i];
    if (e.src == cfg_.src) {
      // A neighbour closer to land is carrying our location: that's our receipt.
      if (rank_of(f) < rank(now_ms)) { link_.on_relay_receipt(now_ms); proof_.carried(e.seq); }
    } else if (take) {
      Location l;
      l.lat1e7 = e.lat1e7; l.lon1e7 = e.lon1e7; l.batt_pc = e.batt_pc;
      relays_.upsert(e.src, e.seq, l, now_ms, e.age_4s * 4000u, theirs == 1 || mine == theirs);
    } else {
      relays_.on_overheard(e.src, e.seq);
    }
  }
}

void BoatNode::handle_signed(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms) {
  const uint8_t type = f.hdr.type;

  // Land's answer to OUR SOS: check the signature with our own key.
  if (type == PKT_ACK && f.ack_src == cfg_.src) {
    // Signature first, so that a forged answer can't make us skip the real one.
    if (verify_signature(cfg_.key, buf, len)) sos_.on_ack(f.ack_seq, f.status);
    return;
  }

  if (type == PKT_ACK) note_answer(f, now_ms);

  if (type == PKT_SOS && f.hdr.hops == 0 && !near_caller(f.hdr.src)) {
    memmove(near_callers_, near_callers_ + 1, sizeof near_callers_ - sizeof near_callers_[0]);
    near_callers_[3] = f.hdr.src;
  }
  // Land's answer has to end up at the caller: boats that heard it call are the ones that reach it.
  const bool last_step = type == PKT_ACK && near_caller(f.ack_src);
  const uint8_t limit = last_step ? K_SUPPRESS_NEAR : K_SUPPRESS;

  // A boat retries an SOS with the same seq but a new ts: that is a new frame to repeat, not a copy.
  // A caller that doesn't know the time sends the same frame each time: there our own clock tells the calls apart,
  // one in 33 s. More often would fill the channel when a caller that hears nobody sends it every 4 s.
  const uint32_t made = f.hdr.ts ? f.hdr.ts : now_ms >> 15;
  const uint16_t key = type == PKT_SOS ? (uint16_t)(f.hdr.seq ^ made ^ (made >> 16)) : f.hdr.seq;
  if (dedup_.seen_then_insert(f.hdr.src, key, type)) {
    stats_.rx_dup++;
    if (type == PKT_SOS && f.hdr.hops == 0) return;  // the caller again: that spares nobody the repeat
    repeats_.heard(f.hdr.src, key, type);           // counts towards staying quiet
    txq_.heard_repeat(buf, limit);             // also while ours waits for a free channel
    return;
  }
  // Leave the channel to it for a moment. Not again within 10 s, so that no number of calls silences the fleet.
  if (type == PKT_SOS && (!hushed_ || now_ms - hush_from_ms_ >= SOS_HUSH_EVERY_MS)) hush(now_ms);

  // Land has it, if the call is from before its answer. Not when the caller's clock is so far off that its next calls
  // would look like that too, nor when it has none.
  if (type == PKT_SOS)
    for (const auto& a : answered_)
      if (a.at && f.hdr.ts && f.hdr.ts <= a.at && a.at - f.hdr.ts < SOS_CALL_GAP_S && call_answered(buf, a.src, a.seq)) return;

  // Someone else's SOS / ACK / CANCEL: repeat it once, after a short random wait.
  // Relays never check signatures (they don't have the key); land does.
  uint32_t jitter;
  if (type == PKT_SOS) {
    const uint8_t r = rank(now_ms);
    jitter = rand_range(JITTER_SOS_MIN_MS, JITTER_SOS_MAX_MS) + (r > 3 ? 3 : r) * (uint32_t)JITTER_SOS_STEP_MS;
  } else {
    jitter = rand_range(JITTER_ACK_MIN_MS, JITTER_ACK_MAX_MS);
  }
  repeats_.schedule(buf, len, f.hdr.src, key, type, now_ms, jitter, limit);
}

// Land has answered an SOS. Each copy of the answer that comes by drops a repeat that is still waiting, and calls
// made before the first one needn't be repeated any more. See call_answered for what this never stops.
void BoatNode::note_answer(const Frame& f, uint32_t now_ms) {
  if (!is_gateway_addr(f.hdr.src)) return;
  repeats_.answered(f.ack_src, f.ack_seq);
  txq_.answered(f.ack_src, f.ack_seq);
  for (const auto& a : answered_) if (a.at && a.src == f.ack_src && a.seq == f.ack_seq) return;
  if (!have_time_) return;
  answered_[answered_next_] = {f.ack_src, f.ack_seq, unix_now(now_ms)};
  answered_next_ = (answered_next_ + 1) % ANSWERS_KEPT;
}

void BoatNode::hush(uint32_t now_ms) { hush_ = hushed_ = true; hush_from_ms_ = now_ms; }

bool BoatNode::near_caller(uint16_t src) const {
  for (uint16_t c : near_callers_) if (c == src) return true;
  return false;
}

// ---------------------------------------------------------------------------
// Timers / transmit path
// ---------------------------------------------------------------------------
// Does a Pi on land that we hear send its beacon in this slot?
bool BoatNode::lands_slot(uint16_t slot, uint32_t now_ms) const {
  const uint8_t turn = slot_turn(slot);
  return turn && link_.turn_heard(turn, now_ms);
}

// Our own slot in this cycle or the next, whichever is still to come.
void BoatNode::plan_own_slot(uint32_t now_ms) {
  if (lands_slot(slot_, now_ms)) move_slot(now_ms);

  // We should have heard something back by now: perhaps a boat we can't hear uses our slot.
  // Where land comes in well, only being heard by land itself counts, not that a neighbour carried us.
  uint32_t at;
  const bool by_land = link_.beacon_strong(now_ms);
  const bool known = by_land ? link_.last_listed(&at) : link_.last_confirmed(&at);
  const uint32_t limit = by_land && LISTED_WINDOW_MS > 6 * cycle_ms(cycle_) ? LISTED_WINDOW_MS : 6 * cycle_ms(cycle_);
  const uint32_t since = known && (int32_t)(at - slot_since_ms_) > 0 ? at : slot_since_ms_;
  if (now_ms - since > limit &&
      (link_.beacon_ok(now_ms) || gw_hops(now_ms) < MAX_STEPS)) move_slot(now_ms);

  const int64_t utc = clock_.utc(now_ms), cyc = cycle_ms(cycle_);
  next_slot_utc_ = utc - utc % cyc + slot_start_ms(slot_);
  if (next_slot_utc_ + SLOT_LEAD_MS <= utc) next_slot_utc_ += cyc;
  next_extra_ = next_relay_ = next_away_ = false;
}

// Our slot is one that a Pi may send its beacon in. We would never hear it there, and drown it for the boats around
// us. So now and then send elsewhere in the next cycle and listen in our own slot.
bool BoatNode::plan_away(uint32_t now_ms) {
  const uint16_t count = cycle_slots(cycle_), from = (uint16_t)rand_range(0, count - 1);
  for (uint16_t i = 0; i < count; ++i) {
    const uint16_t s = (from + i * 37u) % count;
    if (slot_turn(s) || !map_.free(s, now_ms, cycle_)) continue;
    const int64_t utc = clock_.utc(now_ms), cyc = cycle_ms(cycle_);
    next_slot_utc_ = utc - utc % cyc + cyc + slot_start_ms(s);
    next_extra_ = next_away_ = true;
    next_relay_ = false;
    return true;
  }
  return false;
}

// One send in a slot nobody was heard in, some time in the next `within_ms`.
bool BoatNode::plan_free_slot(uint32_t now_ms, uint32_t within_ms) {
  const int64_t utc = clock_.utc(now_ms), cyc = cycle_ms(cycle_);
  const uint16_t count = cycle_slots(cycle_), from = (uint16_t)rand_range(0, count - 1);
  // Best one that was never heard in use, else any: a boat we rarely hear may still be sending in the others, and
  // drown us or be drowned at someone in between.
  int64_t found_at = 0;
  for (uint16_t i = 0; i < count; ++i) {
    const uint16_t s = (from + i * 37u) % count;           // 37 has no factor in common with 114, 228, 456
    if (s == slot_ || lands_slot(s, now_ms) || !map_.free(s, now_ms, cycle_) || (found_at && !map_.never(s))) continue;
    int64_t at = utc - utc % cyc + slot_start_ms(s);
    if (at <= utc) at += cyc;
    if (at - utc > (int64_t)within_ms) continue;
    if (cycle_blocks(cycle_) == 1 && at / BLOCK_MS != utc / BLOCK_MS) continue;    // one location in each 30 s: they are numbered so
    found_at = at;
    if (map_.never(s)) break;
  }
  if (!found_at) return false;
  next_slot_utc_ = found_at;
  next_extra_ = true;
  next_relay_ = next_away_ = false;
  return true;
}

void BoatNode::move_slot(uint32_t now_ms) {
  clash_src_ = 0;
  slot_since_ms_ = now_ms;
  const uint16_t count = cycle_slots(cycle_), from = (uint16_t)rand_range(0, count - 1);
  for (uint16_t i = 0; i < count; ++i) {
    const uint16_t s = (from + i * 37u) % count;
    if (s == slot_ || lands_slot(s, now_ms) || !map_.free(s, now_ms, cycle_)) continue;
    slot_ = s;
    if (!next_extra_) next_slot_utc_ = 0;
    stats_.slot_moves++;
    return;
  }
}

void BoatNode::location_timer(uint32_t now_ms) {
  if (hush_ && now_ms - hush_from_ms_ >= SOS_HUSH_MS) hush_ = false;

  if (!clock_.ok()) {
    // No time from GPS or land yet: at random, about once a cycle.
    if ((int32_t)(now_ms - next_loc_ms_) < 0 || hush_) return;
    next_loc_ms_ = now_ms + rand_range(cycle_ms(cycle_) - cfg_.pos_jitter_ms, cycle_ms(cycle_) + cfg_.pos_jitter_ms);
    loc_extra_ = true;
    send_location(now_ms, 5000);
    return;
  }

  if (next_slot_utc_ == 0) plan_own_slot(now_ms);
  const int64_t late = clock_.utc(now_ms) - next_slot_utc_;
  if (late < -2 * (int64_t)cycle_ms(cycle_)) next_slot_utc_ = 0;      // the clock was set back: plan again
  if (late < (int64_t)SLOT_LEAD_MS) return;

  // One location in each 30 s, as they are numbered by it: with a cycle that
  // short, a boat that has just moved to a later slot waits for the next one.
  if (cycle_blocks(cycle_) == 1 && have_time_ && seq_seeded_ && loc_sent_ && (uint16_t)(loc_seq_ - (uint16_t)(unix_now(now_ms) / 30)) <= 2) {
    next_slot_utc_ += BLOCK_MS;
    return;
  }

  const bool extra = next_extra_;
  const uint32_t rest = cycle_ms(cycle_) * 3 / 4;
  if (late > (int64_t)SLOT_MS / 3 || hush_) {      // the radio was busy, or someone calls SOS: try once more later
    stats_.slot_missed++;
    if (next_away_) next_away_ = false;            // then in our own slot after all, still to come or in the next cycle
    if (extra || !plan_free_slot(now_ms, rest)) plan_own_slot(now_ms);
    return;
  }
  // Now and then listen in our own slot and send in another: two boats that
  // share a slot never hear each other otherwise.
  if (!extra) {
    if (clash_checked_) { clash_src_ = 0; clash_checked_ = false; }      // listened, and it wasn't there again
    const bool listen = clash_src_ != 0 || rand_range(1, cycles_sent_ < 4 ? 4 : 32) == 1;
    if (cycles_sent_ < 255) ++cycles_sent_;
    if (listen && plan_free_slot(now_ms, rest)) { clash_checked_ = clash_src_ != 0; return; }
  }
  if (next_relay_ && relays_.pending(now_ms) < RELAY_SPARE_AT - 1) { plan_own_slot(now_ms); return; }   // others were quicker
  loc_extra_ = extra;
  const bool away = next_away_;
  send_location(now_ms, SLOT_MS - (uint32_t)late);

  // More neighbours waiting than one frame holds: another frame in a slot no
  // boat uses, if there are plenty.
  if (!extra && cycle_blocks(cycle_) > 1 && link_.strong(now_ms) && relays_.pending(now_ms) >= RELAY_SPARE_AT &&
      map_.count_free(now_ms, cycle_) >= RELAY_SPARE_SLOTS && plan_free_slot(now_ms, rest)) {
    next_relay_ = true;
    return;
  }
  if (!extra && slot_turn(slot_) && ++in_turn_ >= std::max<uint8_t>(LISTEN_IN_TURN_EVERY, LISTEN_IN_TURN_BLOCKS / cycle_blocks(cycle_)) &&
      plan_away(now_ms)) { in_turn_ = 0; return; }
  plan_own_slot(now_ms);
  // That send stood for the one in our own slot: there we listen this time.
  if (away) {
    const int64_t cyc = cycle_ms(cycle_), utc = clock_.utc(now_ms);
    if (next_slot_utc_ / cyc == utc / cyc) next_slot_utc_ += cyc;
  }
}

uint32_t BoatNode::next_location_in(uint32_t now_ms) const {
  if (!clock_.ok() || next_slot_utc_ == 0) return 0;
  const int64_t d = next_slot_utc_ + SLOT_LEAD_MS - clock_.utc(now_ms);
  return d <= 0 ? 0 : (uint32_t)d;
}

// Counts up with time (one per 30 s), so a boat that restarts goes on from
// where it was instead of from 1, which others would take for old news.
uint16_t BoatNode::next_loc_seq(uint32_t now_ms) {
  const uint16_t by_time = (uint16_t)(unix_now(now_ms) / 30);
  // Far ahead of the time: the clock was wrong before.
  if (have_time_ && (!seq_seeded_ || seq_newer(by_time, loc_seq_) || (uint16_t)(loc_seq_ - by_time) > 3)) { loc_seq_ = by_time; seq_seeded_ = true; }
  else if (loc_sent_) ++loc_seq_;                       // the last one may never have got a free channel: then its number is still good
  loc_sent_ = false;
  if (loc_seq_ == 0) loc_seq_ = 1;
  return loc_seq_;
}

void BoatNode::send_location(uint32_t now_ms, uint32_t room_ms) {
  const bool in_range = link_.in_range(now_ms);
  uint8_t flags = cycle_heard_ms_ ? cycle_flags(cycle_) : 0;
  if (in_range) flags |= FLAG_IN_RANGE;
  if (fix_) flags |= FLAG_GPS_FIX;
  if (loc_.batt_pc != BATT_UNKNOWN && loc_.batt_pc < LOW_BATT_THRESHOLD_PC) flags |= FLAG_LOW_BATT;

  // Privacy: our own position only goes out during a journey.
  Location own = loc_;
  own.gw_hops = gw_hops(now_ms);
  if (journey_) flags |= FLAG_JOURNEY;
  else { own.lat1e7 = 0; own.lon1e7 = 0; own.spd_cms = 0; own.hdg_cdeg = 0; flags &= ~FLAG_GPS_FIX; }

  // Neighbours farther from land than us. More than one step out this only
  // works because boats closer in pick it up from us.
  RelayEntry entries[PACK_MAX_ENTRIES];
  static_assert(PACK_MAX_ENTRIES >= RELAY_SLOT_ENTRIES, "entries holds either");
  const uint16_t seq = next_loc_seq(now_ms);
  // A land that keeps to the slot clock also knows the short form.
  // Neighbours that don't fit it get every third frame, or this one if nobody else waits.
  bool pack = cycle_heard_ms_ && (own.lat1e7 != 0 || own.lon1e7 != 0);
  uint8_t n = 0;
  if (own.gw_hops <= MAX_STEPS) {
    const Header h = header(PKT_PACK, seq, 0, now_ms);
    const bool others = relays_.needs_long_form(now_ms, own, h);
    if (pack && (!others || long_wait_ < 2)) n = relays_.pick(now_ms, entries, PACK_MAX_ENTRIES, &own, &h);
    if (n == 0) { pack = false; n = relays_.pick(now_ms, entries, RELAY_SLOT_ENTRIES); }
    long_wait_ = others && pack ? long_wait_ + 1 : 0;
  }

  // Out of range, or in range with little to spare: please carry this.
  if (!link_.strong(now_ms) && (journey_ || n)) flags |= FLAG_RELAY_REQ;

  // Not on a journey: our position stays private. If land's beacon is clear,
  // still send an empty "I'm here" now and then, so that land lists us and we
  // carry neighbours. Otherwise stay quiet.
  if (!journey_ && n == 0 && (in_range ? !link_.listing_old(now_ms) : !link_.beacon_ok(now_ms))) return;

  uint8_t buf[MAX_FRAME_LEN];
  const Header h = header(n == 0 ? PKT_POS : pack ? PKT_PACK : PKT_RELAY, seq, flags, now_ms);
  const size_t len = n == 0 ? encode_pos(h, own, buf) : pack ? encode_pack(h, own, entries, n, buf) : encode_relay(h, own, entries, n, buf);
  dedup_.seen_then_insert(cfg_.src, h.seq, h.type);
  proof_.made(h.seq, journey_ && fix_, now_ms);
  if (n) { stats_.tx_relay++; stats_.relayed_entries += n; } else stats_.tx_pos++;
  txq_.drop(PRIO_LOCATION);
  txq_.push(PRIO_LOCATION, buf, len);
  // It may still start a little late: most of the next boat's lead and guard is free.
  const uint32_t air = airtime_ms(len);
  loc_latest_ms_ = now_ms + (room_ms > air ? room_ms - air : 0) + 30;
}

size_t BoatNode::peek_tx(uint8_t* out, uint32_t now_ms) {
  peeked_ms_ = now_ms;
  if (!txq_.empty() && txq_.top_prio() == PRIO_LOCATION && (int32_t)(now_ms - loc_latest_ms_) > 0) {
    txq_.drop(PRIO_LOCATION);
    stats_.slot_missed++;
    if (dropped_ < 255) ++dropped_;
    if (!loc_extra_ && clock_.ok()) plan_free_slot(now_ms, cycle_ms(cycle_) * 3 / 4);
  }
  return txq_.peek(out);
}

bool BoatNode::tx_anyway(uint8_t busy_checks) const {
  switch (txq_.top_prio()) {
    case PRIO_LOCATION: return dropped_ >= LOCATION_DROPS_MAX;     // else its slot runs out first
    case PRIO_REPEAT:   return busy_checks >= LBT_MAX_TRIES_REPEAT || peeked_ms_ - txq_.top_since() >= REPEAT_WAIT_MAX_MS;
    default:            return busy_checks >= LBT_MAX_TRIES;
  }
}

uint32_t BoatNode::tx_backoff_ms() {
  return txq_.top_prio() == PRIO_LOCATION ? rand_range(15, 40) : rand_range(LBT_BACKOFF_MIN_MS, LBT_BACKOFF_MAX_MS);
}

void BoatNode::tick(uint32_t now_ms) {
  sos_.tick(now_ms);
  uint8_t buf[MAX_FRAME_LEN];

  // Own SOS: now, then after 12 s, 30 s, 1, 2, 5 min, every 5 min until answered/cancelled, and in between as long
  // as no other boat was heard passing it on.
  if (sos_.phase() == SosPhase::ACTIVE && sos_.next_retry_ms_from_now(now_ms) == 0) {
    if (sos_.new_call(now_ms)) {
      Header h = header(PKT_SOS, sos_.seq(), journey_ ? FLAG_JOURNEY : 0, now_ms);
      if (sos_.calls() >= SOS_WIDE_FROM) h.ttl = MESH_TTL_MAX;
      encode_sos(cfg_.key, h, loc_, sos_.reason(), sos_.user_id(), sos_frame_);
      hush(now_ms);
    }
    txq_.drop(PRIO_SOS);
    txq_.push(PRIO_SOS, sos_frame_, SOS_LEN);
    sos_.note_tx(now_ms);
    stats_.tx_sos++;
  }

  // SOS just cancelled (button, app): tell everyone once.
  if (sos_.phase() == SosPhase::CANCELED && last_sos_phase_ != SosPhase::CANCELED) {
    const Header h = header(PKT_CANCEL, ++ctl_seq_, 0, now_ms);
    const size_t len = encode_cancel(cfg_.key, h, sos_.seq(), sos_.user_id(), buf);
    dedup_.seen_then_insert(cfg_.src, h.seq, PKT_CANCEL);
    txq_.push(PRIO_CONTROL, buf, len);
    stats_.tx_cancel++;
  }
  // Its answer stays on the light for longer than the call's own steps last.
  if (sos_.phase() == SosPhase::ACKED && last_sos_phase_ != SosPhase::ACKED) { answered_light_ = true; answered_light_ms_ = now_ms; }
  if (sos_.phase() == SosPhase::ACTIVE || sos_.phase() == SosPhase::CANCELED || now_ms - answered_light_ms_ >= SOS_ANSWER_LIGHT_MS) answered_light_ = false;
  last_sos_phase_ = sos_.phase();
  proof_.tick(now_ms);
  if (high_ids_ && now_ms - high_ids_ms_ > HIGH_IDS_KEPT_MS) high_ids_ = false;

  // Repeats for others.
  for (size_t len; (len = repeats_.poll(now_ms, buf)) != 0;) {
    txq_.push(PRIO_REPEAT, buf, len, now_ms);
    stats_.tx_repeat++;
  }

  location_timer(now_ms);
}

// Beyond 162 boats each sends every 2 to 4 minutes, and land gets round to naming a boat less often.
uint32_t BoatNode::proof_age_ms() const { return cycle_ms(cycle_) >= 120000 && cycle_heard_ms_ ? PROOF_MAX_AGE_BIG_MS : PROOF_MAX_AGE_MS; }

LightCode BoatNode::light(uint32_t now_ms) const {
  if (sos_.phase() == SosPhase::ACTIVE) return LightCode::SOS_CALLING;
  if (answered_light_ || sos_.phase() == SosPhase::ACKED) return LightCode::SOS_ANSWERED;
  // A Pi takes any boat's position, but nobody finds one under a number that isn't registered.
  if (!journey_ || !cfg_.registered) return LightCode::NOT_TRACKED;
  const uint32_t age = proof_age_ms();
  if (proof_.on_land(now_ms, age))    return LightCode::TRACKED;
  if (proof_.on_its_way(now_ms, age)) return LightCode::PASSED_ON;
  return LightCode::NOT_TRACKED;
}

void BoatNode::tx_done() {
  if (txq_.top_prio() == PRIO_LOCATION) { dropped_ = 0; loc_sent_ = true; relays_.sent(); }
  txq_.pop();
}

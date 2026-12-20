#include "mesh/relay_table.h"
#include "mesh/codec.h"

void RelayTable::upsert(uint16_t src, uint16_t seq, const Location& loc, uint32_t now_ms) {
  Row* free_row = nullptr;
  Row* oldest = nullptr;
  for (auto& r : rows_) {
    if (r.used && r.src == src) {
      if (!seq_newer(seq, r.seq)) return;          // same or older: keep what we have
      r.seq = seq; r.loc = loc; r.heard_ms = now_ms; r.sends = 0; r.last_sent_ms = 0;
      return;
    }
    if (!r.used && !free_row) free_row = &r;
    if (r.used && (!oldest || r.heard_ms < oldest->heard_ms)) oldest = &r;
  }
  Row* r = free_row ? free_row : oldest;
  if (!r) return;
  *r = Row{};
  r->used = true; r->src = src; r->seq = seq; r->loc = loc; r->heard_ms = now_ms;
}

void RelayTable::on_overheard(uint16_t src, uint16_t seq) {
  for (auto& r : rows_)
    if (r.used && r.src == src && !seq_newer(r.seq, seq)) r.used = false;
}

void RelayTable::on_gateway_ack(uint16_t src, uint16_t seq) {
  on_overheard(src, seq);   // same rule: drop if ours is not newer
}

void RelayTable::expire(uint32_t now_ms) {
  for (auto& r : rows_) {
    if (!r.used) continue;
    if (now_ms - r.heard_ms > RELAY_ENTRY_MAX_AGE_MS) r.used = false;
    else if (r.sends >= RELAY_MAX_SENDS && now_ms - r.last_sent_ms >= RELAY_RESEND_AFTER_MS) r.used = false;
  }
}

uint8_t RelayTable::pick(uint32_t now_ms, RelayEntry* out, uint8_t max) {
  expire(now_ms);
  uint8_t n = 0;
  bool taken[NEARBY_CACHE_SIZE] = {};
  while (n < max) {
    int best = -1;
    for (int i = 0; i < NEARBY_CACHE_SIZE; ++i) {
      const Row& r = rows_[i];
      if (!r.used || taken[i] || r.sends >= RELAY_MAX_SENDS) continue;
      if (r.sends > 0 && now_ms - r.last_sent_ms < RELAY_RESEND_AFTER_MS) continue;
      if (best < 0 || r.heard_ms < rows_[best].heard_ms) best = i;
    }
    if (best < 0) break;
    taken[best] = true;
    Row& r = rows_[best];
    RelayEntry& e = out[n++];
    e.src = r.src; e.seq = r.seq; e.lat1e7 = r.loc.lat1e7; e.lon1e7 = r.loc.lon1e7;
    e.batt_pc = r.loc.batt_pc;
    const uint32_t age_4s = (now_ms - r.heard_ms) / 4000;
    e.age_4s = age_4s > 255 ? 255 : (uint8_t)age_4s;
    r.sends++;
    r.last_sent_ms = now_ms;
  }
  return n;
}

uint8_t RelayTable::pending(uint32_t now_ms) {
  expire(now_ms);
  uint8_t n = 0;
  for (auto& r : rows_) if (r.used && r.sends == 0) ++n;
  return n;
}

uint8_t RelayTable::size() const {
  uint8_t n = 0;
  for (auto& r : rows_) if (r.used) ++n;
  return n;
}

void RelayTable::clear() { for (auto& r : rows_) r = Row{}; }

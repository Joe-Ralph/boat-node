#include "mesh/relay_table.h"
#include "mesh/codec.h"

void RelayTable::upsert(uint16_t src, uint16_t seq, const Location& loc, uint32_t now_ms, uint32_t age_ms, uint8_t copies) {
  Row* free_row = nullptr;
  Row* oldest = nullptr;
  Row* r = nullptr;
  for (auto& x : rows_) {
    if (x.used && x.src == src) {
      // The one we only knew the number of. Somebody else is carrying it: ours to give only if land says it lacks it.
      if (x.other && x.seq == seq) { x.other = false; x.loc = loc; x.made_ms = now_ms - age_ms; return; }
      // Same or older: keep what we have. But a boat that sent before it knew
      // the time numbered from 1, which can look newer than the right numbers
      // after it: what was made minutes later is newer whatever its number.
      if (!seq_newer(seq, x.seq) && (seq == x.seq || (int32_t)(now_ms - age_ms - x.made_ms) < 240000)) return;
      r = &x;
      break;
    }
    if (!x.used && !free_row) free_row = &x;
    // when full, a done row goes before one still to be carried, then the oldest
    if (x.used && (!oldest || x.done > oldest->done ||
                   (x.done == oldest->done && (int32_t)(x.made_ms - oldest->made_ms) < 0))) oldest = &x;
  }
  if (!r) r = free_row ? free_row : oldest;
  const bool same = r->used && r->src == src;
  const uint16_t before = same ? r->seq : 0;
  *r = Row{};
  r->before = before;
  r->used = true; r->src = src; r->seq = seq; r->loc = loc; r->made_ms = now_ms - age_ms; r->copies = copies;
  r->done = copies >= RELAY_MAX_COPIES;
}

void RelayTable::on_overheard(uint16_t src, uint16_t seq) {
  for (auto& r : rows_) {
    if (!r.used || r.src != src) continue;
    if (seq_newer(r.seq, seq)) return;
    // Something newer is on its way, and what we have is old: not to be given under the new number.
    if (r.seq != seq) { r.done = r.other = true; r.picked = r.spare = r.missing = false; r.landed_at = 0; r.before = r.seq; r.seq = seq; }
    if (++r.copies >= RELAY_MAX_COPIES) r.done = true;
    return;
  }
}

void RelayTable::on_gateway_ack(uint16_t src, uint16_t seq, uint16_t gw) {
  for (auto& r : rows_)
    if (r.used && r.src == src && !seq_newer(r.seq, seq)) { r.done = true; r.landed_at = gw; }
}

void RelayTable::on_have(uint16_t seq, uint8_t blocks, const uint8_t bits[], uint16_t gw, bool offline) {
  for (auto& r : rows_) {
    if (!r.used || (uint16_t)(seq - r.seq) >= blocks) continue;
    const uint16_t b = r.src % HAVE_BITS;
    // It sent twice in one cycle: land may have the first of them and not this one.
    if (bits[b / 8] >> (b % 8) & 1 && r.copies == 0 && r.before && (uint16_t)(r.seq - r.before) < blocks) continue;
    if (bits[b / 8] >> (b % 8) & 1 && offline) {
      if (r.landed_at || r.other || r.spare) continue;
      r.spare = true; r.done = r.missing = false; r.copies = RELAY_MAX_COPIES - 1;
    }
    else if (bits[b / 8] >> (b % 8) & 1) { r.done = true; r.landed_at = gw; }
    // The bit can stand for another location of that boat in the same cycle. So the Pi that set it may take it back.
    else if (!r.other && (!r.landed_at || r.landed_at == gw)) { r.landed_at = 0; r.done = false; r.copies = 0; r.missing = true; }
  }
}

// This carrier's own order: scattered, another one for every boat's every location.
uint32_t RelayTable::turn(const Row& r) const {
  uint32_t z = r.src * 40503u ^ own_src_ * 30011u ^ r.seq * 2654435761u;
  z ^= z >> 13; z *= 0x5BD1E995u;
  return z ^ z >> 15;
}

void RelayTable::expire(uint32_t now_ms) {
  for (auto& r : rows_)
    if (r.used && now_ms - r.made_ms > RELAY_ENTRY_MAX_AGE_MS) r.used = false;
}

uint8_t RelayTable::pick(uint32_t now_ms, RelayEntry* out, uint8_t max, const Location* own, const Header* h) {
  expire(now_ms);
  for (auto& r : rows_) r.picked = false;
  uint8_t n = 0;
  bool taken[NEARBY_CACHE_SIZE] = {};
  if (own)
    for (int i = 0; i < NEARBY_CACHE_SIZE; ++i) taken[i] = !fits_pack(*h, *own, entry(rows_[i], now_ms));
  while (n < max) {
    int best = -1;
    for (int i = 0; i < NEARBY_CACHE_SIZE; ++i) {
      const Row& r = rows_[i];
      if (!r.used || r.done || taken[i]) continue;
      if (best < 0) { best = i; continue; }
      const Row& b = rows_[best];
      if (r.copies != b.copies) { if (r.copies < b.copies) best = i; continue; }
      if (r.missing != b.missing) { if (r.missing) best = i; continue; }
      if (turn(r) > turn(b)) best = i;
    }
    if (best < 0) break;
    taken[best] = true;
    Row& r = rows_[best];
    r.picked = true;
    out[n++] = entry(r, now_ms);
  }
  return n;
}

void RelayTable::sent() {
  for (auto& r : rows_) {
    if (!r.used || !r.picked) continue;              // a row that got a newer location meanwhile isn't
    r.picked = false;
    if (++r.copies >= RELAY_MAX_COPIES) r.done = true;
  }
}

RelayEntry RelayTable::entry(const Row& r, uint32_t now_ms) {
  RelayEntry e;
  e.src = r.src; e.seq = r.seq; e.lat1e7 = r.loc.lat1e7; e.lon1e7 = r.loc.lon1e7; e.batt_pc = r.loc.batt_pc;
  const uint32_t age_4s = (now_ms - r.made_ms) / 4000;
  e.age_4s = age_4s > 255 ? 255 : (uint8_t)age_4s;
  return e;
}

bool RelayTable::needs_long_form(uint32_t now_ms, const Location& own, const Header& h) {
  expire(now_ms);
  for (auto& r : rows_) if (r.used && !r.done && r.copies == 0 && !fits_pack(h, own, entry(r, now_ms))) return true;
  return false;
}

uint8_t RelayTable::pending(uint32_t now_ms) {
  expire(now_ms);
  uint8_t n = 0;
  for (auto& r : rows_) if (r.used && !r.done && r.copies == 0) ++n;
  return n;
}

uint8_t RelayTable::size() const {
  uint8_t n = 0;
  for (auto& r : rows_) if (r.used && !r.done) ++n;
  return n;
}

void RelayTable::clear() { for (auto& r : rows_) r = Row{}; }

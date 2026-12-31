#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"

// Slot arithmetic and the shared clock (see "Slots" in constants.h). Pure.

// Time on air of a frame of n bytes at SF9 / 125 kHz / CR 4/5, explicit header, CRC on.
constexpr uint32_t airtime_ms(size_t n) {
  const uint32_t blocks = (8 * (uint32_t)n - 4 * MESH_SF + 28 + 16 + 4 * MESH_SF - 1) / (4 * MESH_SF);
  return (uint32_t)((MESH_PREAMBLE + 4.25f + 8 + blocks * MESH_CR) * 4.096f + 0.5f);
}

constexpr uint8_t  cycle_blocks(uint8_t code) { return CYCLE_BLOCKS[code]; }
constexpr uint32_t cycle_ms(uint8_t code)     { return CYCLE_BLOCKS[code] * BLOCK_MS; }
constexpr uint16_t cycle_slots(uint8_t code)  { return CYCLE_BLOCKS[code] * SLOTS_PER_BLOCK; }
constexpr uint32_t slot_start_ms(uint16_t slot) {
  return (slot / SLOTS_PER_BLOCK) * BLOCK_MS + LAND_WINDOW_MS + (slot % SLOTS_PER_BLOCK) * SLOT_MS;
}
// The slot a moment of the cycle falls in, -1 in land's window.
constexpr int slot_at(uint32_t in_cycle_ms) {
  const uint32_t in_block = in_cycle_ms % BLOCK_MS;
  return in_block < LAND_WINDOW_MS ? -1 : (int)((in_cycle_ms / BLOCK_MS) * SLOTS_PER_BLOCK + (in_block - LAND_WINDOW_MS) / SLOT_MS);
}

// The turns of the Pis on land (see LAND_TURNS). 0 is land's window at the start of the block.
constexpr uint8_t  turn_of(uint16_t gw_src)    { return (uint8_t)((gw_src - ADDR_GATEWAY_MIN) % LAND_TURNS); }
constexpr uint32_t turn_start_ms(uint8_t turn) { return turn ? BLOCK_MS - turn * LAND_TURN_MS : 0; }
constexpr uint32_t beacon_at_ms(uint8_t turn)  { return turn ? turn_start_ms(turn) + TURN_BEACON_AT_MS : BEACON_AT_MS; }
constexpr uint32_t turn_end_ms(uint8_t turn)   { return turn ? turn_start_ms(turn) + LAND_TURN_MS : LAND_WINDOW_MS; }
// Whose turn a boat's slot falls into, 0 if in none.
constexpr uint8_t  slot_turn(uint16_t slot) {
  const uint32_t left = BLOCK_MS - LAND_WINDOW_MS - (slot % SLOTS_PER_BLOCK) * SLOT_MS;    // from the slot's start to the block's end
  return left <= (LAND_TURNS - 1) * LAND_TURN_MS ? (uint8_t)((left + LAND_TURN_MS - 1) / LAND_TURN_MS) : 0;
}
// Which turn a beacon went out in, from the second in it.
constexpr uint8_t  turn_at(uint32_t unix_s) {
  const uint32_t left = BLOCK_MS / 1000 - unix_s % (BLOCK_MS / 1000);
  return left < LAND_TURNS ? (uint8_t)left : 0;
}

constexpr uint8_t cycle_code_of(uint8_t flags) { return (flags & FLAG_CYCLE_MASK) >> FLAG_CYCLE_SHIFT; }
constexpr uint8_t cycle_flags(uint8_t code)    { return (uint8_t)(code << FLAG_CYCLE_SHIFT); }

// How long the cycle should be for this many boats. `now` keeps it from flapping at the edges.
// turns: how many Pis about have one of the turns at the end of the block. Each takes two of the boats' slots.
inline uint8_t cycle_for(uint16_t boats, uint8_t now, uint8_t turns = 0) {
  const uint16_t room = SLOTS_PER_BLOCK - 2 * turns - 1, per_block = room < BOATS_PER_BLOCK ? room : BOATS_PER_BLOCK;
  // With one block and hardly a free slot in it, the boats whose own slot is in a Pi's turn never get through, so land
  // can't count them either: go to two blocks while some room is left.
  const auto fits = [&](uint8_t code) { return CYCLE_BLOCKS[code] * per_block - (code == 1 ? 2 * turns : 0); };
  uint8_t c = 1;
  while (c < CYCLE_CODE_MAX && boats > fits(c)) ++c;
  if (c < now && boats > fits(now - 1) * 9 / 10) c = now;
  return c;
}

// Unix time in ms, from GPS sentences or land's beacon.
//
// A GPS sentence arrives some tens of ms after the second it names, later still
// if a send was in the way, never early. So the best of the last 16 is the one
// that puts the clock furthest ahead.
class SlotClock {
public:
  void gps_second(uint32_t unix_s, uint32_t now_ms) {
    const int64_t off = (int64_t)unix_s * 1000 - now_ms;
    if (src_ != GPS || off - offset_ > 1500 || offset_ - off > 5000) {   // first fix, or the clock was wrong
      for (auto& o : ring_) o = off;
      src_ = GPS;
    }
    ring_[head_] = off;
    head_ = (head_ + 1) % N;
    offset_ = ring_[0];
    for (const auto& o : ring_) if (o > offset_) offset_ = o;
    last_gps_ms_ = now_ms;
  }
  // Land's beacon was on air until now: used by a boat whose GPS gives no time.
  void beacon(uint32_t unix_s, size_t len, uint32_t now_ms) {
    if (src_ == GPS && now_ms - last_gps_ms_ < 30u * 60u * 1000u) return;
    offset_ = (int64_t)(unix_s - unix_s % (BLOCK_MS / 1000)) * 1000 + beacon_at_ms(turn_at(unix_s)) + airtime_ms(len) - now_ms;
    src_ = BEACON;
  }
  bool    ok() const { return src_ != NONE; }
  int64_t utc(uint32_t now_ms) const { return offset_ + now_ms; }

private:
  static constexpr uint8_t N = 16;
  enum Src : uint8_t { NONE, BEACON, GPS };
  Src      src_ = NONE;
  int64_t  offset_ = 0, ring_[N] = {};
  uint8_t  head_ = 0;
  uint32_t last_gps_ms_ = 0;
};

// Who was last heard sending a location in each slot of the cycle.
class SlotMap {
public:
  void clear() { for (auto& e : e_) e = Entry{}; }
  void heard(uint16_t slot, uint16_t src, uint32_t now_ms) { if (slot < MAX) e_[slot] = {src, now_ms / 1000 + 1}; }
  // A slot nobody was heard in during the last two and a half cycles.
  bool free(uint16_t slot, uint32_t now_ms, uint8_t code) const {
    return slot < MAX && (e_[slot].at_s == 0 || now_ms / 1000 + 1 - e_[slot].at_s > cycle_ms(code) / 1000 * 5 / 2);
  }

  // No boat was ever heard in it.
  bool never(uint16_t slot) const { return slot < MAX && e_[slot].at_s == 0; }

  uint16_t count_free(uint32_t now_ms, uint8_t code) const {
    uint16_t n = 0;
    for (uint16_t s = 0; s < cycle_slots(code); ++s) n += free(s, now_ms, code);
    return n;
  }

private:
  static constexpr uint16_t MAX = cycle_slots(CYCLE_CODE_MAX);
  struct Entry { uint16_t src = 0; uint32_t at_s = 0; };
  Entry e_[MAX];
};

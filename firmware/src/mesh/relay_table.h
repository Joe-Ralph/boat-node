#pragma once
#include <stdint.h>
#include "mesh/constants.h"
#include "mesh/packet.h"

// Neighbours' latest locations that an in-range boat carries to land.
// One row per neighbour; a newer seq replaces an older one. A row is done
// when land lists it in a beacon, when another in-range boat is overheard
// carrying it (or something newer), when it is older than 15 min, or after
// RELAY_MAX_SENDS carries without an acknowledgement.

class RelayTable {
public:
  // A neighbour asked to be carried.
  void upsert(uint16_t src, uint16_t seq, const Location& loc, uint32_t now_ms);

  // Another boat was overheard carrying (src, seq): drop ours if not newer.
  void on_overheard(uint16_t src, uint16_t seq);

  // Land listed (src, seq) in a beacon.
  void on_gateway_ack(uint16_t src, uint16_t seq);

  // Pick up to `max` rows for the next RELAY frame, oldest first.
  // Marks them carried. Returns how many were written to out.
  uint8_t pick(uint32_t now_ms, RelayEntry* out, uint8_t max);

  // Rows waiting for their first carry.
  uint8_t pending(uint32_t now_ms);

  uint8_t size() const;
  void    clear();

private:
  struct Row {
    bool     used = false;
    uint16_t src = 0, seq = 0;
    Location loc;
    uint32_t heard_ms = 0;
    uint32_t last_sent_ms = 0;
    uint8_t  sends = 0;
  };
  Row rows_[NEARBY_CACHE_SIZE];

  void expire(uint32_t now_ms);
};

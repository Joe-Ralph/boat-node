#pragma once
#include <stdint.h>
#include "mesh/constants.h"
#include "mesh/packet.h"

// Neighbours' latest locations that a boat closer to land carries there.
// One row per neighbour; a newer seq replaces an older one and starts over.
//
// A location is wanted on land once. Rows nobody has carried yet go first, and
// among them those that land has said it lacks. When more wait than a frame
// holds, each carrier takes them in an order of its own that changes with every
// location: carriers that can't hear each other then don't all send the same
// ones, and no boat is always left behind. A frame with room left repeats rows carried once, by us or by
// a boat we overheard: its slot is ours anyway, and the first copy may not
// have arrived. A row is done after RELAY_MAX_COPIES, when land lists it in a
// beacon, or when it is older than 15 min. Every 30 s land also says whose
// locations of the last cycle it has: those are done too, and the ones it
// lacks are wanted again, however often they were carried, unless another Pi
// has said that it has them. That covers boats
// near land as well: their rows wait here only in case land missed them. Done rows stay in the table, so
// the same location heard again by another way isn't taken for a new one.

class RelayTable {
public:
  void begin(uint16_t own_src) { own_src_ = own_src; }

  // A neighbour asked to be carried. age_ms: how old the location already is.
  // copies: 1 if land has probably heard it already (a boat in range with weak
  // beacons), so it waits behind those that depend on us; RELAY_MAX_COPIES if
  // it is only to be carried should land say that it is missing.
  void upsert(uint16_t src, uint16_t seq, const Location& loc, uint32_t now_ms, uint32_t age_ms = 0, uint8_t copies = 0);

  // Another boat was overheard carrying (src, seq).
  void on_overheard(uint16_t src, uint16_t seq);

  // Land listed (src, seq) in a beacon.
  void on_gateway_ack(uint16_t src, uint16_t seq, uint16_t gw = ADDR_GATEWAY_MIN);

  // The Pi `gw` said which boats' locations it has (bit src % HAVE_BITS) of the
  // `blocks` seqs up to and including this one: one send cycle.
  // offline: it has them for itself only, its internet is down. Rows it has then may go out once more where a frame has
  // room, for another Pi to hear: after all that no Pi has, so that what the far boats say still gets as far as this one.
  void on_have(uint16_t seq, uint8_t blocks, const uint8_t bits[], uint16_t gw = ADDR_GATEWAY_MIN, bool offline = false);

  // Pick up to `max` rows for the next RELAY frame. They count as carried once
  // sent() says that the frame went out. Returns how many were written to out. With `own`, only rows that fit into
  // a PACK frame of a boat there with this header.
  uint8_t pick(uint32_t now_ms, RelayEntry* out, uint8_t max, const Location* own = nullptr, const Header* h = nullptr);

  // The frame of the last pick() is on air.
  void sent();

  // Is a row waiting for its first carry that a PACK frame can't take? (An older
  // boat's sequence numbers don't follow the time.)
  bool needs_long_form(uint32_t now_ms, const Location& own, const Header& h);

  // Rows waiting for their first carry.
  uint8_t pending(uint32_t now_ms);

  uint8_t size() const;       // rows not done
  void    clear();

private:
  struct Row {
    bool     used = false;
    bool     done = false;
    bool     other = false;        // loc is an older one than seq: only the number of the newer was overheard
    bool     spare = false;        // has had its one more copy for the sake of another Pi
    bool     picked = false;       // in the frame that is waiting to go out
    uint8_t  copies = 0;
    uint16_t src = 0, seq = 0;
    uint16_t before = 0;           // the seq this one replaced, 0 = none
    Location loc;
    uint32_t made_ms = 0;
    bool     missing = false;      // land said that it lacks this one
    uint16_t landed_at = 0;        // the Pi that said it has it, 0 = none. That another Pi lacks it then means nothing
  };
  Row rows_[NEARBY_CACHE_SIZE];
  uint16_t own_src_ = 0;

  void expire(uint32_t now_ms);
  uint32_t turn(const Row& r) const;
  static RelayEntry entry(const Row& r, uint32_t now_ms);
};

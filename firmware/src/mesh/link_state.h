#pragma once
#include <stdint.h>
#include "mesh/constants.h"

// Decides whether this boat is in range of the land gateway.
//
// In range needs BOTH:
//   - a beacon heard directly (hops == 0) with SNR >= BEACON_SNR_MIN_DB in the
//     last BEACON_TIMEOUT_MS (3 beacons + margin), and
//   - land listing at least one of this boat's own sends as heard directly,
//     with fewer than SEND_MISS_LIMIT sends in a row unlisted since.
// The second rule catches "I can hear land but land can't hear me".
//
// Out of range splits into RELAYED (a neighbour carried our location in the
// last 5 min, or land listed it as carried) and ISOLATED.

enum class LinkPhase : uint8_t { IN_RANGE, RELAYED, ISOLATED };

class LinkState {
public:
  // A send of our own location (POS or RELAY) with this seq just went out.
  void on_own_send(uint16_t seq, uint32_t now_ms);

  // A beacon arrived. `direct_self` / `relayed_self` are the seqs of OUR frames
  // that land listed as heard directly / carried by a relay.
  void on_beacon(uint32_t now_ms, float snr_db, bool direct,
                 const uint16_t* direct_self, uint8_t n_direct,
                 const uint16_t* relayed_self, uint8_t n_relayed);

  // We overheard a neighbour's RELAY frame that carries our location.
  void on_relay_receipt(uint32_t now_ms);

  LinkPhase phase(uint32_t now_ms) const;
  bool in_range(uint32_t now_ms) const { return phase(now_ms) == LinkPhase::IN_RANGE; }

  // A clear beacon was heard recently (land may or may not hear us yet).
  bool beacon_ok(uint32_t now_ms) const;

  uint8_t consecutive_missed() const { return missed_; }

private:
  struct Sent { uint16_t seq; uint32_t at_ms; uint8_t state; };  // 0 free, 1 pending, 2 done
  static constexpr uint8_t RING = 6;
  Sent     sent_[RING] = {};
  uint8_t  head_ = 0;

  uint32_t last_good_beacon_ms_ = 0;
  bool     have_good_beacon_    = false;
  bool     acked_since_drop_    = false;
  uint8_t  missed_              = 0;
  uint32_t last_receipt_ms_     = 0;
  bool     have_receipt_        = false;
};

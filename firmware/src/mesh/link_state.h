#pragma once
#include <stdint.h>
#include "mesh/constants.h"

// Decides whether this boat is in range of the land gateway.
//
// In range needs BOTH:
//   - a beacon heard directly (hops == 0) with SNR >= BEACON_SNR_MIN_DB in the
//     last BEACON_TIMEOUT_MS (3 beacons + margin), and
//   - land having listed this boat as heard directly in the last
//     LISTED_WINDOW_MS. A beacon has room for 8 boats, so land lists them in
//     turn; one listing stands for all sends since.
// The second rule catches "I can hear land but land can't hear me".
//
// A boat in range whose beacons are weak still asks its neighbours to carry
// it: its own frame may or may not reach land.
//
// Out of range splits into RELAYED (a neighbour carried our location in the
// last 5 min, or land listed it as carried) and ISOLATED.

enum class LinkPhase : uint8_t { IN_RANGE, RELAYED, ISOLATED };

class LinkState {
public:
  // A beacon arrived. direct_self / relayed_self: land listed us as heard
  // directly / as carried by a relay.
  void on_beacon(uint32_t now_ms, float snr_db, bool direct, bool direct_self, bool relayed_self);

  // We overheard a neighbour's RELAY frame that carries our location.
  void on_relay_receipt(uint32_t now_ms);

  LinkPhase phase(uint32_t now_ms) const;
  bool in_range(uint32_t now_ms) const { return phase(now_ms) == LinkPhase::IN_RANGE; }

  // In range, and land's signal has some margin.
  bool strong(uint32_t now_ms) const { return in_range(now_ms) && snr_avg_ >= BEACON_SNR_STRONG_DB; }

  // Beacons with some margin: land should hear us too.
  bool beacon_strong(uint32_t now_ms) const { return beacon_ok(now_ms) && snr_avg_ >= BEACON_SNR_STRONG_DB; }

  // A clear beacon was heard recently (land may or may not hear us yet).
  bool beacon_ok(uint32_t now_ms) const;

  // Any beacon at all lately: land may well hear some of what we send.
  bool heard_land(uint32_t now_ms) const { return heard_any_ && now_ms - last_any_beacon_ms_ <= LISTED_WINDOW_MS; }

  // Land listed us, but not lately: time to be heard again.
  bool listing_old(uint32_t now_ms) const { return listed_ && now_ms - last_listed_ms_ > LISTED_WINDOW_MS / 2; }

  // When land last listed us as heard directly. False if never.
  bool last_listed(uint32_t* at_ms) const { *at_ms = last_listed_ms_; return listed_; }

  // When land or a neighbour last showed that it has our location. False if never.
  bool last_confirmed(uint32_t* at_ms) const;

private:
  uint32_t last_good_beacon_ms_ = 0;
  bool     have_good_beacon_    = false;
  float    snr_avg_             = 0;
  uint32_t last_any_beacon_ms_  = 0;
  bool     heard_any_           = false;
  uint32_t last_listed_ms_      = 0;
  bool     listed_              = false;
  uint32_t last_receipt_ms_     = 0;
  bool     have_receipt_        = false;
};

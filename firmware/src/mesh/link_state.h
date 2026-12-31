#pragma once
#include <stdint.h>
#include "mesh/constants.h"

// Decides whether this boat is in range of land.
//
// There can be several Pis on land. Each is judged by itself: the average of a
// near one's signal and a far one's says nothing about either.
//
// In range needs BOTH, from the same Pi:
//   - a beacon heard directly (hops == 0) with SNR >= BEACON_SNR_MIN_DB in the
//     last BEACON_TIMEOUT_MS (3 beacons + margin), and
//   - this boat listed as heard directly in the last LISTED_WINDOW_MS. A beacon
//     has room for 8 boats, so a Pi lists them in turn; one listing stands for
//     all sends since.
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
  // A beacon arrived from the Pi with this address. direct_self / relayed_self:
  // it listed us as heard directly / as carried by a relay. cycle: the code it
  // names, 0 if none.
  void on_beacon(uint32_t now_ms, uint16_t gw, float snr_db, bool direct, bool direct_self, bool relayed_self, uint8_t cycle = 0);

  // Another frame from this Pi: enough to know that it is there, and when it sends.
  void on_gateway_heard(uint32_t now_ms, uint16_t gw) { row(gw, now_ms).seen_ms = now_ms; }

  // We overheard a neighbour's RELAY frame that carries our location.
  void on_relay_receipt(uint32_t now_ms);

  LinkPhase phase(uint32_t now_ms) const;
  bool in_range(uint32_t now_ms) const { return phase(now_ms) == LinkPhase::IN_RANGE; }

  // In range of a Pi whose signal has some margin.
  bool strong(uint32_t now_ms) const;

  // Beacons with some margin: land should hear us too.
  bool beacon_strong(uint32_t now_ms) const;

  // A clear beacon was heard recently (land may or may not hear us yet).
  bool beacon_ok(uint32_t now_ms) const;

  // Any beacon at all lately: land may well hear some of what we send.
  bool heard_land(uint32_t now_ms) const;

  // Land listed us, but not lately: time to be heard again.
  bool listing_old(uint32_t now_ms) const { uint32_t at; return last_listed(&at) && now_ms - at > LISTED_WINDOW_MS / 2; }

  // When land last listed us as heard directly. False if never.
  bool last_listed(uint32_t* at_ms) const;

  // When land or a neighbour last showed that it has our location. False if never.
  bool last_confirmed(uint32_t* at_ms) const;

  // The longest send cycle that a Pi heard lately names: two boats that hear
  // different Pis can still drown each other, and slots only work if both go by
  // the same cycle. 0 if none.
  uint8_t cycle(uint32_t now_ms) const;

  // Was a Pi with this turn on the radio heard lately?
  bool turn_heard(uint8_t turn, uint32_t now_ms) const;

private:
  struct Gateway {
    uint16_t src = 0;                 // 0: free
    bool     beacon = false, good = false, listed = false;
    uint8_t  cycle = 0;
    float    snr_avg = 0;
    uint32_t good_ms = 0, any_ms = 0, listed_ms = 0, cycle_ms = 0;
    uint32_t seen_ms = 0;             // any frame from it; any_ms: a beacon
  };
  Gateway  gw_[GATEWAYS_KEPT];
  uint32_t last_receipt_ms_ = 0;
  bool     have_receipt_    = false;

  Gateway& row(uint16_t gw, uint32_t now_ms);
  static bool ok(const Gateway& g, uint32_t now_ms) { return g.src && g.good && now_ms - g.good_ms <= BEACON_TIMEOUT_MS; }
  static bool in(const Gateway& g, uint32_t now_ms) { return ok(g, now_ms) && g.listed && now_ms - g.listed_ms <= LISTED_WINDOW_MS; }
};

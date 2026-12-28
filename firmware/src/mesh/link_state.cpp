#include "mesh/link_state.h"

void LinkState::on_beacon(uint32_t now_ms, float snr_db, bool direct, bool direct_self, bool relayed_self) {
  if (direct) { last_any_beacon_ms_ = now_ms; heard_any_ = true; }
  if (direct && snr_db >= BEACON_SNR_MIN_DB) {
    snr_avg_ = beacon_ok(now_ms) ? (snr_avg_ + snr_db) / 2 : snr_db;
    last_good_beacon_ms_ = now_ms;
    have_good_beacon_ = true;
  }
  if (direct_self) {
    last_listed_ms_ = now_ms;
    listed_ = true;
  } else if (relayed_self) {
    // Land got it, but through a neighbour: not proof that land hears us.
    on_relay_receipt(now_ms);
  }
}

void LinkState::on_relay_receipt(uint32_t now_ms) {
  last_receipt_ms_ = now_ms;
  have_receipt_ = true;
}

bool LinkState::beacon_ok(uint32_t now_ms) const {
  return have_good_beacon_ && now_ms - last_good_beacon_ms_ <= BEACON_TIMEOUT_MS;
}

LinkPhase LinkState::phase(uint32_t now_ms) const {
  if (beacon_ok(now_ms) && listed_ && now_ms - last_listed_ms_ <= LISTED_WINDOW_MS) return LinkPhase::IN_RANGE;
  if (have_receipt_ && now_ms - last_receipt_ms_ <= RELAY_RECEIPT_WINDOW_MS) return LinkPhase::RELAYED;
  return LinkPhase::ISOLATED;
}

bool LinkState::last_confirmed(uint32_t* at_ms) const {
  if (!listed_ && !have_receipt_) return false;
  *at_ms = !have_receipt_ || (listed_ && (int32_t)(last_listed_ms_ - last_receipt_ms_) > 0) ? last_listed_ms_ : last_receipt_ms_;
  return true;
}

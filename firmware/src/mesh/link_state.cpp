#include "mesh/link_state.h"

namespace {
bool contains(const uint16_t* v, uint8_t n, uint16_t x) {
  for (uint8_t i = 0; i < n; ++i) if (v[i] == x) return true;
  return false;
}
}  // namespace

void LinkState::on_own_send(uint16_t seq, uint32_t now_ms) {
  sent_[head_] = {seq, now_ms, 1};
  head_ = (head_ + 1) % RING;
}

void LinkState::on_beacon(uint32_t now_ms, float snr_db, bool direct,
                          const uint16_t* direct_self, uint8_t n_direct,
                          const uint16_t* relayed_self, uint8_t n_relayed) {
  if (direct && snr_db >= BEACON_SNR_MIN_DB) {
    last_good_beacon_ms_ = now_ms;
    have_good_beacon_ = true;
  }

  for (auto& s : sent_) {
    if (s.state != 1) continue;
    if (contains(direct_self, n_direct, s.seq)) {
      s.state = 2;
      missed_ = 0;
      acked_since_drop_ = true;
    } else if (contains(relayed_self, n_relayed, s.seq)) {
      // Land got it, but through a neighbour: not proof that land hears us.
      s.state = 2;
      last_receipt_ms_ = now_ms;
      have_receipt_ = true;
    } else if (now_ms - s.at_ms >= SEND_ACK_WINDOW_MS) {
      s.state = 2;
      if (missed_ < 255) ++missed_;
      if (missed_ >= SEND_MISS_LIMIT) acked_since_drop_ = false;
    }
  }
}

void LinkState::on_relay_receipt(uint32_t now_ms) {
  last_receipt_ms_ = now_ms;
  have_receipt_ = true;
}

bool LinkState::beacon_ok(uint32_t now_ms) const {
  return have_good_beacon_ && (now_ms - last_good_beacon_ms_) <= BEACON_TIMEOUT_MS;
}

LinkPhase LinkState::phase(uint32_t now_ms) const {
  if (beacon_ok(now_ms) && acked_since_drop_ && missed_ < SEND_MISS_LIMIT) return LinkPhase::IN_RANGE;
  if (have_receipt_ && (now_ms - last_receipt_ms_) <= RELAY_RECEIPT_WINDOW_MS) return LinkPhase::RELAYED;
  return LinkPhase::ISOLATED;
}

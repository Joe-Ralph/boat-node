#include "mesh/link_state.h"
#include "mesh/slots.h"

static constexpr uint32_t FORGOTTEN_MS = 60u * 60u * 1000u;

// This Pi's row, else a free one, else that of the Pi not heard for longest. One we are in range of stays.
LinkState::Gateway& LinkState::row(uint16_t gw, uint32_t now_ms) {
  Gateway* r = nullptr;
  for (auto& g : gw_) if (g.src && g.src != gw && now_ms - g.seen_ms > FORGOTTEN_MS) g = Gateway{};     // or its times would wrap
  for (auto& g : gw_) {
    if (g.src == gw) return g;
    if (!r || (r->src && (!g.src || (in(g, now_ms) == in(*r, now_ms) ? (int32_t)(g.seen_ms - r->seen_ms) < 0 : in(*r, now_ms))))) r = &g;
  }
  *r = Gateway{};
  r->src = gw;
  return *r;
}

void LinkState::on_beacon(uint32_t now_ms, uint16_t gw, float snr_db, bool direct, bool direct_self, bool relayed_self, uint8_t cycle) {
  Gateway& g = row(gw, now_ms);
  g.any_ms = g.seen_ms = now_ms;
  g.beacon = true;
  if (cycle) { g.cycle = cycle; g.cycle_ms = now_ms; }
  if (direct && snr_db >= BEACON_SNR_MIN_DB) {
    g.snr_avg = ok(g, now_ms) ? (g.snr_avg + snr_db) / 2 : snr_db;
    g.good_ms = now_ms;
    g.good = true;
  }
  if (direct_self) {
    g.listed_ms = now_ms;
    g.listed = true;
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
  for (const auto& g : gw_) if (ok(g, now_ms)) return true;
  return false;
}

bool LinkState::beacon_strong(uint32_t now_ms) const {
  for (const auto& g : gw_) if (ok(g, now_ms) && g.snr_avg >= BEACON_SNR_STRONG_DB) return true;
  return false;
}

bool LinkState::strong(uint32_t now_ms) const {
  for (const auto& g : gw_) if (in(g, now_ms) && g.snr_avg >= BEACON_SNR_STRONG_DB) return true;
  return false;
}

bool LinkState::heard_land(uint32_t now_ms) const {
  for (const auto& g : gw_) if (g.beacon && now_ms - g.any_ms <= LISTED_WINDOW_MS) return true;
  return false;
}

LinkPhase LinkState::phase(uint32_t now_ms) const {
  for (const auto& g : gw_) if (in(g, now_ms)) return LinkPhase::IN_RANGE;
  if (have_receipt_ && now_ms - last_receipt_ms_ <= RELAY_RECEIPT_WINDOW_MS) return LinkPhase::RELAYED;
  return LinkPhase::ISOLATED;
}

bool LinkState::last_listed(uint32_t* at_ms) const {
  bool any = false;
  *at_ms = 0;
  for (const auto& g : gw_)
    if (g.src && g.listed && (!any || (int32_t)(g.listed_ms - *at_ms) > 0)) { *at_ms = g.listed_ms; any = true; }
  return any;
}

bool LinkState::last_confirmed(uint32_t* at_ms) const {
  const bool listed = last_listed(at_ms);
  if (!listed && !have_receipt_) return false;
  if (have_receipt_ && (!listed || (int32_t)(last_receipt_ms_ - *at_ms) > 0)) *at_ms = last_receipt_ms_;
  return true;
}

uint8_t LinkState::cycle(uint32_t now_ms) const {
  uint8_t c = 0;
  for (const auto& g : gw_) if (g.src && g.cycle > c && now_ms - g.cycle_ms <= CYCLE_KEPT_MS) c = g.cycle;
  return c;
}

bool LinkState::turn_heard(uint8_t turn, uint32_t now_ms) const {
  for (const auto& g : gw_) if (g.src && turn_of(g.src) == turn && now_ms - g.seen_ms <= TURN_KEPT_MS) return true;
  return false;
}

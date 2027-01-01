#include "node/position_proof.h"

static constexpr uint32_t FORGOTTEN_MS = 60u * 60u * 1000u;

void PositionProof::made(uint16_t seq, bool usable, uint32_t now_ms) {
  for (auto& s : sent_) if (s.used && s.seq == seq) { s.usable = usable; s.ms = now_ms; return; }     // the last one never went out
  sent_[next_] = {now_ms, seq, true, usable};
  next_ = (next_ + 1) % KEPT;
}

const PositionProof::Sent* PositionProof::find(uint16_t seq) const {
  for (const auto& s : sent_) if (s.used && s.seq == seq) return &s;
  return nullptr;
}

void PositionProof::take(Newest& n, uint32_t made_ms) {
  if (!n.set || (int32_t)(made_ms - n.ms) > 0) n = {made_ms, true};
}

void PositionProof::land_has(uint16_t seq) {
  const Sent* s = find(seq);
  if (s && s->usable) take(land_, s->ms);
}

// The map doesn't say which one. So all of them must be good, and the oldest counts.
void PositionProof::land_has_one_of(uint16_t last, uint8_t blocks) {
  const Sent* oldest = nullptr;
  for (const auto& s : sent_) {
    if (!s.used || (uint16_t)(last - s.seq) >= blocks) continue;
    if (!s.usable) return;
    if (!oldest || (int32_t)(s.ms - oldest->ms) < 0) oldest = &s;
  }
  if (oldest) take(land_, oldest->ms);
}

void PositionProof::carried(uint16_t seq) {
  const Sent* s = find(seq);
  if (s && s->usable) take(way_, s->ms);
}

void PositionProof::tick(uint32_t now_ms) {
  for (auto& s : sent_) if (s.used && now_ms - s.ms > FORGOTTEN_MS) s.used = false;
  if (land_.set && now_ms - land_.ms > FORGOTTEN_MS) land_.set = false;
  if (way_.set && now_ms - way_.ms > FORGOTTEN_MS) way_.set = false;
}

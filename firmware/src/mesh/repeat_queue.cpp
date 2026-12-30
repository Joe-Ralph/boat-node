#include "mesh/repeat_queue.h"
#include "mesh/codec.h"
#include "mesh/packet.h"
#include <string.h>

bool RepeatQueue::schedule(const uint8_t* frame, size_t len, uint16_t src, uint16_t seq,
                           uint8_t type, uint32_t now_ms, uint32_t jitter_ms, uint8_t limit) {
  if (len > MAX_FRAME_LEN) return false;
  for (auto& s : slots_)
    if (s.fwd.matches(src, seq, type)) return false;     // already waiting
  for (auto& s : slots_) {
    if (s.fwd.state != FwdState::EMPTY) continue;
    memcpy(s.buf, frame, len);
    s.len = (uint8_t)len;
    if (!bump_hops(s.buf, len)) return false;           // past TTL
    s.fwd.start(src, seq, type, now_ms, jitter_ms, s.buf[OFF_HOPS], s.buf[OFF_TTL], limit);
    return true;
  }
  return false;
}

void RepeatQueue::heard(uint16_t src, uint16_t seq, uint8_t type) {
  for (auto& s : slots_)
    if (s.fwd.matches(src, seq, type)) s.fwd.heard();
}

void RepeatQueue::answered(uint16_t src, uint16_t seq) {
  for (auto& s : slots_)
    if (s.fwd.state == FwdState::PENDING && call_answered(s.buf, src, seq)) s.fwd.state = FwdState::EMPTY;
}

size_t RepeatQueue::poll(uint32_t now_ms, uint8_t* out) {
  for (auto& s : slots_) {
    const FwdState st = s.fwd.tick(now_ms);
    if (st == FwdState::DONE) {
      memcpy(out, s.buf, s.len);
      s.fwd.state = FwdState::EMPTY;
      return s.len;
    }
    if (st == FwdState::SUPPRESSED || st == FwdState::DROP_TTL) s.fwd.state = FwdState::EMPTY;
  }
  return 0;
}

uint8_t RepeatQueue::in_flight() const {
  uint8_t n = 0;
  for (auto& s : slots_) if (s.fwd.state == FwdState::PENDING) ++n;
  return n;
}

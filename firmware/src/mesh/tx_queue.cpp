#include "mesh/tx_queue.h"
#include "mesh/codec.h"
#include <string.h>

bool TxQueue::push(uint8_t prio, const uint8_t* frame, size_t len, uint32_t now_ms) {
  if (len == 0 || len > MAX_FRAME_LEN) return false;
  int slot = -1;
  for (int i = 0; i < CAP; ++i) if (!items_[i].used) { slot = i; break; }
  if (slot < 0) {
    // Full: evict the oldest of the lowest priority, if lower than ours.
    int victim = -1;
    for (int i = 0; i < CAP; ++i) {
      const Item& it = items_[i];
      if (victim < 0 || it.prio < items_[victim].prio ||
          (it.prio == items_[victim].prio && it.order < items_[victim].order)) victim = i;
    }
    if (victim < 0 || items_[victim].prio >= prio) return false;
    items_[victim].used = false;
    --size_;
    slot = victim;
  }
  Item& it = items_[slot];
  it.used = true; it.prio = prio; it.order = next_order_++; it.len = (uint8_t)len; it.heard = 0; it.since = now_ms;
  memcpy(it.buf, frame, len);
  ++size_;
  return true;
}

int TxQueue::best() const {
  int b = -1;
  for (int i = 0; i < CAP; ++i) {
    const Item& it = items_[i];
    if (!it.used) continue;
    if (b < 0 || it.prio > items_[b].prio ||
        (it.prio == items_[b].prio && it.order < items_[b].order)) b = i;
  }
  return b;
}

size_t TxQueue::peek(uint8_t* out) const {
  const int b = best();
  if (b < 0) return 0;
  memcpy(out, items_[b].buf, items_[b].len);
  return items_[b].len;
}

uint8_t TxQueue::top_prio() const {
  const int b = best();
  return b < 0 ? 0 : items_[b].prio;
}

uint32_t TxQueue::top_since() const {
  const int b = best();
  return b < 0 ? 0 : items_[b].since;
}

void TxQueue::drop(uint8_t prio) {
  for (auto& it : items_)
    if (it.used && it.prio == prio) { it.used = false; --size_; }
}

void TxQueue::heard_repeat(const uint8_t* f, uint8_t limit) {
  for (auto& it : items_)
    if (it.used && it.prio == PRIO_REPEAT && it.buf[2] == f[2] && memcmp(it.buf + 4, f + 4, 8) == 0 && ++it.heard >= limit) {
      it.used = false;
      --size_;
    }
}

void TxQueue::answered(uint16_t src, uint16_t seq) {
  for (auto& it : items_)
    if (it.used && it.prio == PRIO_REPEAT && call_answered(it.buf, src, seq)) { it.used = false; --size_; }
}

void TxQueue::pop() {
  const int b = best();
  if (b < 0) return;
  items_[b].used = false;
  --size_;
}

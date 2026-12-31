#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"
#include "mesh/forwarding.h"

// Frames this boat will repeat for others (SOS, land's SOS answers, cancels).
// Each waits a random moment; if `limit` other boats are heard repeating
// the same frame first, this boat stays quiet. Hop count is bumped (and the
// CRC rewritten) when the frame is queued; frames past their TTL are dropped.

class RepeatQueue {
public:
  // Returns false if the frame is past its TTL or the queue is full.
  bool schedule(const uint8_t* frame, size_t len, uint16_t src, uint16_t seq,
                uint8_t type, uint32_t now_ms, uint32_t jitter_ms, uint8_t limit = K_SUPPRESS);

  // Another copy of (src, seq, type) was overheard.
  void heard(uint16_t src, uint16_t seq, uint8_t type);

  // Land has answered this SOS: no need to repeat it.
  void answered(uint16_t src, uint16_t seq);

  // If a frame is due, copy it to out and return its length; else 0.
  size_t poll(uint32_t now_ms, uint8_t* out);

  uint8_t in_flight() const;

private:
  struct Slot {
    ForwardSlot fwd;
    uint8_t     buf[MAX_FRAME_LEN];
    uint8_t     len = 0;
  };
  Slot slots_[MAX_INFLIGHT_FWD];
};

#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"

// Outgoing frames waiting for the radio, highest priority first,
// first-in-first-out within a priority.

enum TxPrio : uint8_t {
  PRIO_LOCATION = 0,   // own POS / RELAY bundle
  PRIO_REPEAT   = 1,   // repeating someone else's SOS / ACK / CANCEL
  PRIO_CONTROL  = 2,   // own CANCEL, gateway beacon
  PRIO_SOS      = 3,   // own SOS, land's SOS answer
};

class TxQueue {
public:
  static constexpr uint8_t CAP = 16;        // repeats can wait up to 10 s for a free channel while several boats call

  // When full, a higher-priority frame evicts the oldest lowest-priority one.
  bool push(uint8_t prio, const uint8_t* frame, size_t len, uint32_t now_ms = 0);

  // Copy the next frame out without removing it. Returns length, 0 if empty.
  size_t peek(uint8_t* out) const;
  void   pop();
  uint32_t top_since() const;               // when the frame peek() gives was pushed
  uint8_t top_prio() const;                 // of the frame peek() gives; only when not empty()
  void   drop(uint8_t prio);                // forget every frame of this priority

  // Another boat was heard repeating a frame we still have waiting as a repeat (same type, src, seq, ts):
  // after `limit` of them ours isn't needed any more.
  void   heard_repeat(const uint8_t* frame, uint8_t limit);

  // Land has answered this SOS: drop our repeat of it.
  void   answered(uint16_t src, uint16_t seq);

  uint8_t size() const { return size_; }
  bool    empty() const { return size_ == 0; }

private:
  struct Item { uint8_t prio; uint32_t order; uint8_t len; uint8_t buf[MAX_FRAME_LEN]; bool used; uint8_t heard; uint32_t since; };
  Item     items_[CAP] = {};
  uint8_t  size_ = 0;
  uint32_t next_order_ = 0;

  int best() const;
};

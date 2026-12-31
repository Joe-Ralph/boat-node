#pragma once
#include <stdint.h>

// Who has shown that it has this boat's position? The status light goes by this,
// so it may only say what a frame from land or from another boat has proved.
//
// Proof names a location by its number (seq). It counts only for a location that
// told land where the person is: sent on a journey, with a GPS fix at the time.
// And it counts from when that location was made, not from when we heard of it.

class PositionProof {
public:
  // We queue a location with this number. usable: it says where we are.
  void made(uint16_t seq, bool usable, uint32_t now_ms);

  // A Pi's beacon names it.
  void land_has(uint16_t seq);
  // A Pi's map has our bit: of the `blocks` numbers that end with `last` it has one of ours.
  void land_has_one_of(uint16_t last, uint8_t blocks);
  // A boat nearer land has it in a frame of its own.
  void carried(uint16_t seq);

  // Is it proved for a position no older than max_age_ms?
  bool on_land(uint32_t now_ms, uint32_t max_age_ms) const { return land_.set && now_ms - land_.ms <= max_age_ms; }
  bool on_its_way(uint32_t now_ms, uint32_t max_age_ms) const { return way_.set && now_ms - way_.ms <= max_age_ms; }

  void forget() { *this = PositionProof{}; }
  // Drops what is too old, so that nothing comes back when millis() wraps.
  void tick(uint32_t now_ms);

private:
  static constexpr uint8_t KEPT = 16;             // the last sends: more than one light window's worth
  struct Sent { uint32_t ms = 0; uint16_t seq = 0; bool used = false, usable = false; } sent_[KEPT];
  struct Newest { uint32_t ms = 0; bool set = false; } land_, way_;
  uint8_t next_ = 0;

  static void take(Newest& n, uint32_t made_ms);
  const Sent* find(uint16_t seq) const;
};

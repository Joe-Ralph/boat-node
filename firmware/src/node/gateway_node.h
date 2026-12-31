#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"
#include "mesh/packet.h"
#include "mesh/codec.h"
#include "mesh/dedup.h"
#include "mesh/slots.h"
#include "mesh/tx_queue.h"

// Land-gateway protocol logic, hardware-free.
//
// Used by the bench gateway firmware (app/gateway_main.cpp, a spare BoatNode
// board) and by the host fleet simulation. Phase 2 ports the same behaviour
// to a listener script on the Raspberry Pi that drives the SX1302.
//
// - Every frame heard is handed to `on_frame` (the backend uplink).
// - Every 30 s, in its turn on the slot clock (mesh/slots.h), a beacon goes
//   out. It says how long the fleet's send cycle is, and lists boats: those
//   heard directly in turn, the longest unlisted first, then with room left
//   those that arrived inside RELAY frames. A HAVE frame after it says whose
//   locations of the last cycle arrived at all.
// - An SOS whose signature checks out gets a signed ACK straight away
//   (and again, at most every 8 s, while copies of the call keep coming).

class GatewayNode {
public:
  using KeyLookup = bool (*)(uint16_t boat_src, uint8_t key_out[16], void* ctx);
  using FrameSink = void (*)(const Frame& f, const uint8_t* raw, size_t len,
                             float snr_db, void* ctx);

  void begin(uint16_t gw_src, KeyLookup keys, FrameSink sink, void* ctx, uint32_t now_ms);
  void set_unix_time(uint32_t unix_s, uint32_t now_ms);

  void on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms);
  void tick(uint32_t now_ms);
  void set_offline(bool offline) { offline_ = offline; }   // what it hears goes no further: boats are told

  size_t peek_tx(uint8_t* out) const { return txq_.peek(out); }
  void   tx_done() { txq_.pop(); }

  uint32_t sos_acked() const { return sos_acked_; }
  uint32_t sos_bad_sig() const { return sos_bad_sig_; }
  uint16_t boats_heard(uint32_t now_ms) const;   // in the last 10 min, directly or carried
  uint8_t  cycle_code() const { return cycle_; }

private:
  struct Boat {
    uint16_t src = 0, seq = 0;                // newest location
    bool     used = false, direct = false, carried = false, listed = false, fresh = false;
    uint32_t heard_ms = 0, direct_ms = 0, listed_ms = 0, seq_ms = 0;
  };
  static constexpr uint16_t BOATS_CAP = 300;
  Boat     boats_[BOATS_CAP];
  uint8_t  cycle_ = 1;
  uint8_t  cycle_told_ = 0;           // the longest cycle boats named: after a restart land doesn't know all boats yet
  uint32_t begin_ms_ = 0;
  uint32_t turn_ms_[LAND_TURNS] = {};  // when another gateway with this turn was last heard, 0 = never

  struct SosSeen { uint16_t src, seq; uint32_t last_ack_ms; bool used; uint32_t ts; };
  SosSeen  sos_[8] = {};
  uint8_t  sos_head_ = 0;

  uint16_t  src_ = ADDR_GATEWAY_MIN;
  uint16_t  beacon_seq_ = 0;
  uint16_t  ack_seq_ = 0;
  uint32_t  next_beacon_ms_ = 0;      // without a clock
  int64_t   last_block_ = -1;         // the 30 s block the last beacon went out in
  SlotClock clock_;
  KeyLookup keys_ = nullptr;
  FrameSink sink_ = nullptr;
  void*     ctx_ = nullptr;
  DedupCache dedup_;
  TxQueue   txq_;
  uint8_t   again_[ACK_LEN] = {};     // the last SOS answer, to send once more
  uint32_t  again_ms_ = 0;
  bool      again_due_ = false;
  bool      offline_ = false;
  uint32_t  sos_acked_ = 0, sos_bad_sig_ = 0;

  uint32_t unix_now(uint32_t now_ms) const;
  void note(uint16_t src, uint16_t seq, bool direct, uint32_t now_ms);
  void send_beacon(uint32_t now_ms);
  void answer_sos(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms);
};

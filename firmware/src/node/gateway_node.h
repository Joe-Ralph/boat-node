#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"
#include "mesh/packet.h"
#include "mesh/codec.h"
#include "mesh/dedup.h"
#include "mesh/tx_queue.h"

// Land-gateway protocol logic, hardware-free.
//
// Used by the bench gateway firmware (app/gateway_main.cpp, a spare BoatNode
// board) and by the host fleet simulation. Phase 2 ports the same behaviour
// to a listener script on the Raspberry Pi that drives the SX1302.
//
// - Every frame heard is handed to `on_frame` (the backend uplink).
// - Every BEACON_INTERVAL_MS a beacon goes out listing what land heard:
//   locations heard directly, and locations carried inside RELAY frames.
//   Each listing is announced in two beacons, so one missed beacon is harmless.
// - An SOS whose signature checks out gets a signed ACK straight away
//   (and again, at most every 20 s, if the boat keeps repeating it).

class GatewayNode {
public:
  using KeyLookup = bool (*)(uint16_t boat_src, uint8_t key_out[16], void* ctx);
  using FrameSink = void (*)(const Frame& f, const uint8_t* raw, size_t len,
                             float snr_db, void* ctx);

  void begin(uint16_t gw_src, KeyLookup keys, FrameSink sink, void* ctx, uint32_t now_ms);
  void set_unix_time(uint32_t unix_s, uint32_t now_ms);

  void on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms);
  void tick(uint32_t now_ms);

  size_t peek_tx(uint8_t* out) const { return txq_.peek(out); }
  void   tx_done() { txq_.pop(); }

  uint32_t sos_acked() const { return sos_acked_; }
  uint32_t sos_bad_sig() const { return sos_bad_sig_; }

private:
  struct Pending { uint16_t src, seq; uint8_t announced; bool direct; bool used; };
  static constexpr uint8_t PENDING_CAP = 32;
  Pending  pending_[PENDING_CAP] = {};

  struct SosSeen { uint16_t src, seq; uint32_t last_ack_ms; bool used; };
  SosSeen  sos_[8] = {};
  uint8_t  sos_head_ = 0;

  uint16_t  src_ = ADDR_GATEWAY_MIN;
  uint16_t  beacon_seq_ = 0;
  uint16_t  ack_seq_ = 0;
  uint32_t  next_beacon_ms_ = 0;
  bool      have_time_ = false;
  uint32_t  unix_base_ = 0, unix_at_ms_ = 0;
  KeyLookup keys_ = nullptr;
  FrameSink sink_ = nullptr;
  void*     ctx_ = nullptr;
  DedupCache dedup_;
  TxQueue   txq_;
  uint32_t  sos_acked_ = 0, sos_bad_sig_ = 0;

  uint32_t unix_now(uint32_t now_ms) const;
  void note(uint16_t src, uint16_t seq, bool direct);
  void answer_sos(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms);
};

#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"
#include "mesh/packet.h"
#include "mesh/codec.h"
#include "mesh/dedup.h"
#include "mesh/link_state.h"
#include "mesh/relay_table.h"
#include "mesh/repeat_queue.h"
#include "mesh/sos_state.h"
#include "mesh/tx_queue.h"

// The whole boat-side protocol, hardware-free so it runs in host tests.
// The Arduino glue (app/boat_main.cpp) feeds it radio frames, GPS, battery,
// button presses and the clock, and sends whatever next_tx() hands back.

struct BoatConfig {
  uint16_t src = 0;                    // mesh id, 1..0xFFEF
  uint8_t  key[16] = {};               // per-boat secret for SOS / ACK / CANCEL
  uint32_t pos_interval_ms = POS_INTERVAL_S * 1000;
  uint32_t pos_jitter_ms   = POS_JITTER_S * 1000;
  uint16_t last_sos_seq    = 0;        // from NVS so SOS seqs never repeat after reboot
};

enum class LedPattern : uint8_t {
  SOS_ACTIVE,      // red fast
  SOS_ACKED,       // green pulse
  IN_RANGE,        // green
  RELAYED,         // blue blink
  ISOLATED,        // amber
};

struct NodeStats {
  uint32_t rx_ok = 0, rx_bad = 0, rx_dup = 0;
  uint32_t tx_pos = 0, tx_relay = 0, tx_sos = 0, tx_repeat = 0, tx_cancel = 0;
  uint32_t relayed_entries = 0;
};

class BoatNode {
public:
  void begin(const BoatConfig& cfg, uint32_t now_ms);

  // --- inputs -------------------------------------------------------------
  void on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms);
  void set_fix(bool valid, int32_t lat1e7, int32_t lon1e7, uint16_t spd_cms, uint16_t hdg_cdeg);
  void set_unix_time(uint32_t unix_s, uint32_t now_ms);    // from GPS
  void set_battery(uint8_t pct);                           // BATT_UNKNOWN if no sensor
  void set_journey(bool active) { journey_ = active; }     // own location only sent when true
  bool journey() const { return journey_; }
  void trigger_sos(uint8_t reason, uint16_t user_id, uint32_t now_ms);
  void cancel_sos(uint32_t now_ms);

  // Drive timers. Call often (every loop).
  void tick(uint32_t now_ms);

  // --- outputs ------------------------------------------------------------
  // Next frame for the radio (highest priority first). Call tx_done() once
  // it has actually gone out; if the channel was busy, just try again later.
  size_t peek_tx(uint8_t* out) const { return txq_.peek(out); }
  void   tx_done() { txq_.pop(); }

  LinkPhase  link(uint32_t now_ms) const { return link_.phase(now_ms); }
  LedPattern led(uint32_t now_ms) const;
  SosPhase   sos_phase() const { return sos_.phase(); }
  uint16_t   sos_seq() const { return sos_.seq(); }
  uint8_t    relay_backlog() const { return relays_.size(); }
  uint32_t   unix_now(uint32_t now_ms) const;
  const NodeStats& stats() const { return stats_; }
  uint16_t   src() const { return cfg_.src; }

private:
  BoatConfig  cfg_;
  DedupCache  dedup_;
  LinkState   link_;
  RelayTable  relays_;
  RepeatQueue repeats_;
  SosState    sos_;
  TxQueue     txq_;
  NodeStats   stats_;

  Location loc_;
  bool     fix_ = false;
  bool     journey_ = false;
  uint16_t loc_seq_ = 0;
  uint16_t ctl_seq_ = 0;
  uint32_t next_loc_ms_ = 0;
  uint32_t last_loc_tx_ms_ = 0;
  bool     early_armed_ = false;
  bool     have_time_ = false;
  uint32_t unix_at_ms_ = 0;
  uint32_t unix_base_ = 0;
  bool     time_from_gps_ = false;
  SosPhase last_sos_phase_ = SosPhase::IDLE;
  uint32_t rng_ = 1;

  uint32_t rand_range(uint32_t lo, uint32_t hi);
  Header   header(uint8_t type, uint16_t seq, uint8_t flags, uint32_t now_ms) const;
  void     send_location(uint32_t now_ms);
  void     schedule_next_location(uint32_t now_ms);
  void     handle_beacon(const Frame& f, float snr_db, uint32_t now_ms);
  void     handle_location(const Frame& f, uint32_t now_ms);
  void     handle_relay(const Frame& f, uint32_t now_ms);
  void     handle_signed(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms);
};

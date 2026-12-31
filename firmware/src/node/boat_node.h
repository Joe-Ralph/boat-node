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
#include "mesh/slots.h"
#include "mesh/sos_state.h"
#include "mesh/tx_queue.h"
#include "node/position_proof.h"
#include "node/status_light.h"

// The whole boat-side protocol, hardware-free so it runs in host tests.
// The Arduino glue (app/boat_main.cpp) feeds it radio frames, GPS, battery,
// button presses and the clock, and sends whatever next_tx() hands back.

struct BoatConfig {
  uint16_t src = 0;                    // mesh id, 1..0xFFEF
  uint8_t  key[16] = {};               // per-boat secret for SOS / ACK / CANCEL
  uint32_t pos_jitter_ms   = POS_JITTER_S * 1000;   // while there is no clock to take a slot from
  uint16_t last_sos_seq    = 0;        // from NVS so SOS seqs never repeat after reboot
  bool     registered      = true;     // false: an id of its own making, so land can't tell whose boat it is
};

struct NodeStats {
  uint32_t rx_ok = 0, rx_bad = 0, rx_dup = 0;
  uint32_t tx_pos = 0, tx_relay = 0, tx_sos = 0, tx_repeat = 0, tx_cancel = 0;
  uint32_t relayed_entries = 0;
  uint32_t slot_moves = 0, slot_missed = 0;
};

class BoatNode {
public:
  void begin(const BoatConfig& cfg, uint32_t now_ms);

  // --- inputs -------------------------------------------------------------
  void on_rx(const uint8_t* buf, size_t len, float snr_db, uint32_t now_ms);
  void set_fix(bool valid, int32_t lat1e7, int32_t lon1e7, uint16_t spd_cms, uint16_t hdg_cdeg);
  // From GPS, as soon as a sentence with a new second has been read: the slots hang on it.
  void set_unix_time(uint32_t unix_s, uint32_t now_ms);
  void set_battery(uint8_t pct);                           // BATT_UNKNOWN if no sensor
  void set_journey(bool active);                           // own location only sent when true
  bool journey() const { return journey_; }
  void trigger_sos(uint8_t reason, uint16_t user_id, uint32_t now_ms);
  void cancel_sos(uint32_t now_ms);

  // Drive timers. Call often (every loop).
  void tick(uint32_t now_ms);

  // --- outputs ------------------------------------------------------------
  // Next frame for the radio (highest priority first). Call tx_done() once it
  // has actually gone out. If the channel was busy, ask again after
  // tx_backoff_ms(), until tx_anyway() says to stop listening and send. A
  // location is dropped here once its slot is too far gone to send it in.
  size_t   peek_tx(uint8_t* out, uint32_t now_ms);
  void     tx_done();
  bool     tx_anyway(uint8_t busy_checks) const;
  uint32_t tx_backoff_ms();

  LinkPhase  link(uint32_t now_ms) const { return link_.phase(now_ms); }
  LightCode  light(uint32_t now_ms) const;                 // see status_light.h and docs/boatnode-light.md
  bool       battery_low() const { return batt_low_; }     // for the light; false without a sensor
  SosPhase   sos_phase() const { return sos_.phase(); }
  uint16_t   sos_seq() const { return sos_.seq(); }
  uint8_t    relay_backlog() const { return relays_.size(); }
  uint32_t   unix_now(uint32_t now_ms) const;
  const NodeStats& stats() const { return stats_; }
  uint16_t   src() const { return cfg_.src; }
  uint8_t    cycle_code() const { return cycle_; }
  uint16_t   slot() const { return slot_; }
  bool       slotted() const { return clock_.ok(); }
  // How long until our next location goes out (ms); 0 if that isn't known. The GPS receiver sleeps by it.
  uint32_t   next_location_in(uint32_t now_ms) const;

private:
  BoatConfig  cfg_;
  DedupCache  dedup_;
  LinkState   link_;
  RelayTable  relays_;
  RepeatQueue repeats_;
  SosState    sos_;
  TxQueue     txq_;
  PositionProof proof_;                // who has our position
  bool     high_ids_ = false;          // boats with ids from HAVE_BITS up are about: a bit in land's map may be theirs
  uint32_t high_ids_ms_ = 0;
  NodeStats   stats_;

  Location loc_;
  bool     fix_ = false;
  bool     journey_ = false;
  uint16_t loc_seq_ = 0;
  bool     loc_sent_ = true;           // it went out
  uint16_t ctl_seq_ = 0;
  uint32_t next_loc_ms_ = 0;           // without a clock
  uint32_t loc_latest_ms_ = 0;         // the queued location may start until here
  uint8_t  dropped_ = 0;               // locations in a row that found the channel busy until their slot was over
  bool     loc_extra_ = false;         // it is already a second chance

  // Slots
  SlotClock clock_;
  SlotMap  map_;
  uint8_t  cycle_ = CYCLE_CODE_DEFAULT;
  bool     cycle_from_land_ = false;
  uint32_t cycle_heard_ms_ = 0;
  uint16_t slot_ = 0;
  uint32_t slot_since_ms_ = 0;
  int64_t  next_slot_utc_ = 0;         // 0 = not planned
  bool     next_extra_ = false;        // not our own slot: a second chance, or while we listen in ours
  bool     next_relay_ = false;        // a free slot, only for neighbours still waiting
  uint16_t clash_src_ = 0;             // heard once in our slot
  bool     clash_checked_ = false;     // we listened there since
  uint8_t  cycles_sent_ = 0;
  uint8_t  in_turn_ = 0;               // sends in a slot that a Pi may use, since we last listened there
  bool     next_away_ = false;         // the next send is instead of the one in our own slot
  uint32_t hush_from_ms_ = 0;
  bool     hush_ = false;              // now
  bool     hushed_ = false;            // ever, so hush_from_ms_ counts
  uint8_t  long_wait_ = 0;             // frames since neighbours that need the long form had one
  uint32_t hop_heard_ms_[MAX_STEPS] = {};    // when a boat 0, 1, 2 .. steps from land was last heard well,
  uint32_t hop_before_ms_[MAX_STEPS] = {};  // and the time before that
  uint8_t  hop_heard_[MAX_STEPS] = {};
  bool     seq_seeded_ = false;
  uint16_t near_callers_[4] = {};      // boats whose SOS we heard from themselves, newest last
  struct Answered { uint16_t src, seq; uint32_t at; } answered_[ANSWERS_KEPT] = {};   // when we first heard land answer which SOS
  uint8_t  answered_next_ = 0;
  uint32_t peeked_ms_ = 0;             // when peek_tx was last asked
  bool     have_time_ = false;
  uint32_t unix_at_ms_ = 0;
  uint32_t unix_base_ = 0;
  bool     time_from_gps_ = false;
  uint8_t  sos_frame_[SOS_LEN] = {};   // our last new call
  SosPhase last_sos_phase_ = SosPhase::IDLE;
  bool     answered_light_ = false;    // land has our call: the light says so for SOS_ANSWER_LIGHT_MS
  uint32_t answered_light_ms_ = 0;
  bool     batt_low_ = false;
  uint32_t rng_ = 1;

  uint32_t rand_range(uint32_t lo, uint32_t hi);
  Header   header(uint8_t type, uint16_t seq, uint8_t flags, uint32_t now_ms) const;
  uint16_t next_loc_seq(uint32_t now_ms);
  void     send_location(uint32_t now_ms, uint32_t room_ms);
  void     location_timer(uint32_t now_ms);
  void     plan_own_slot(uint32_t now_ms);
  bool     plan_free_slot(uint32_t now_ms, uint32_t within_ms);
  void     move_slot(uint32_t now_ms);
  bool     lands_slot(uint16_t slot, uint32_t now_ms) const;
  bool     plan_away(uint32_t now_ms);
  void     set_cycle(uint8_t code, bool from_land, uint32_t now_ms);
  void     note_boat(const Frame& f, size_t len, float snr_db, uint32_t now_ms);
  void     note_id(uint16_t src, uint32_t now_ms) { if (src >= HAVE_BITS) { high_ids_ = true; high_ids_ms_ = now_ms; } }
  uint32_t proof_age_ms() const;
  uint8_t  gw_hops(uint32_t now_ms) const;
  uint8_t  rank(uint32_t now_ms) const;
  bool     near_caller(uint16_t src) const;
  void     note_answer(const Frame& f, uint32_t now_ms);
  void     hush(uint32_t now_ms);
  void     handle_beacon(const Frame& f, size_t len, float snr_db, uint32_t now_ms);
  void     handle_location(const Frame& f, uint32_t now_ms);
  void     keep(const Frame& f, uint32_t now_ms);
  void     handle_relay(const Frame& f, uint32_t now_ms);
  void     handle_signed(const Frame& f, const uint8_t* buf, size_t len, uint32_t now_ms);
};

#pragma once
#include <stdint.h>

// BoatNode mesh protocol v3 constants.
// Design: one shared LoRa channel for every boat and the land gateway.
// Boats in range of the gateway send straight to land and carry their
// out-of-range neighbours' latest locations. Boats out of range ask
// neighbours to pass their location on. See docs/boatnode-v3-relay.md.

// ---------------------------------------------------------------------------
// Radio PHY (shared by boats and the land gateway)
// ---------------------------------------------------------------------------
constexpr float    MESH_FREQ_MHZ          = 865.2f;
constexpr uint8_t  MESH_SF                = 9;
constexpr float    MESH_BW_KHZ            = 125.0f;
constexpr uint8_t  MESH_CR                = 5;        // 4/5
constexpr uint8_t  MESH_SYNC_WORD         = 0x12;     // private (LoRaWAN public = 0x34)
constexpr int8_t   MESH_TX_DBM            = 17;       // takes about 87 mA from the supply while sending; 14 takes about 30
constexpr uint16_t MESH_PREAMBLE          = 8;

// ---------------------------------------------------------------------------
// Wire-level constants
// ---------------------------------------------------------------------------
constexpr uint8_t  PKT_MAGIC              = 0xBA;
constexpr uint8_t  PKT_VER                = 0x03;

enum PktType : uint8_t {
  PKT_POS    = 0x01,   // boat location
  PKT_SOS    = 0x02,   // distress, signed
  PKT_ACK    = 0x03,   // land's answer to an SOS, signed
  PKT_CANCEL = 0x04,   // SOS cancelled, signed
  PKT_RELAY  = 0x05,   // in-range boat: own location + neighbours' locations
  PKT_BEACON = 0x06,   // land gateway: "I'm here" + what it received
  PKT_HAVE   = 0x07,   // land gateway: whose locations of the last 30 s it has (older boats ignore it)
  PKT_PACK   = 0x09,   // RELAY with entries of 6 bytes in place of 14 (older boats ignore it)
};

// Header flags byte
constexpr uint8_t  FLAG_IN_RANGE          = 0x01;
constexpr uint8_t  FLAG_RELAY_REQ         = 0x02;   // "please pass this on"
constexpr uint8_t  FLAG_JOURNEY           = 0x04;   // own location may be tracked
constexpr uint8_t  FLAG_GPS_FIX           = 0x08;
constexpr uint8_t  FLAG_LOW_BATT          = 0x10;
// In a frame from land (beacon, HAVE) the same bit says: this Pi can't pass on what it hears, its internet is down.
constexpr uint8_t  FLAG_LAND_OFFLINE      = 0x10;
// Bits 5-7: how long the fleet's send cycle is (see "Slots"). 0 = not said (older firmware).
constexpr uint8_t  FLAG_CYCLE_SHIFT       = 5;
constexpr uint8_t  FLAG_CYCLE_MASK        = 0xE0;

// Address space
constexpr uint16_t ADDR_BROADCAST         = 0xFFFF;
constexpr uint16_t ADDR_GATEWAY_MIN       = 0xFFF0;   // 0xFFF0..0xFFFE = land gateways
constexpr uint16_t ADDR_BOAT_MAX          = 0xFFEF;
inline bool is_gateway_addr(uint16_t a) { return a >= ADDR_GATEWAY_MIN && a != ADDR_BROADCAST; }

// ---------------------------------------------------------------------------
// Mesh protocol
// ---------------------------------------------------------------------------
constexpr uint8_t  MESH_TTL_DEFAULT       = 6;      // boats with low antennas need this many repeats to land; older boats take no more
constexpr uint8_t  MESH_TTL_MAX           = 10;     // for an SOS that stays without an answer
constexpr uint8_t  K_SUPPRESS             = 2;      // stay quiet after hearing 2 repeats
constexpr uint16_t JITTER_POS_MIN_MS      = 200;
constexpr uint16_t JITTER_POS_MAX_MS      = 800;
constexpr uint16_t JITTER_SOS_MIN_MS      = 50;
constexpr uint16_t JITTER_SOS_MAX_MS      = 950;    // long enough to hear others' repeats (267 ms each) and stay quiet
constexpr uint16_t JITTER_SOS_STEP_MS     = 400;    // per step from land: boats in range repeat first, the others mostly needn't
constexpr uint16_t JITTER_ACK_MIN_MS      = 50;
constexpr uint16_t JITTER_ACK_MAX_MS      = 2000;
constexpr uint8_t  K_SUPPRESS_NEAR        = 4;      // boats that heard the caller itself keep at it a little longer
constexpr uint8_t  MAX_INFLIGHT_FWD       = 16;     // a call that finds no room here is never repeated
constexpr uint8_t  DEDUP_CACHE_SIZE       = 64;
constexpr uint8_t  ANSWERS_KEPT           = 16;     // calls we know land has answered
constexpr uint8_t  SOS_CALL_GAP_S         = 12;     // a caller's next call comes no sooner than this
constexpr uint8_t  NEARBY_CACHE_SIZE      = 96;     // neighbours a boat can carry for
constexpr uint8_t  RELAY_MAX_ENTRIES      = 6;      // neighbours per RELAY frame on the wire (older firmware sends 6)
constexpr uint8_t  RELAY_SLOT_ENTRIES     = 3;      // of them, what fits in one slot (73 B, 431 ms)
constexpr uint8_t  PACK_MAX_ENTRIES       = 7;      // neighbours per PACK frame, one slot (71 B, 410 ms)
constexpr uint8_t  BEACON_MAX_ACKS        = 8;      // direct + relayed acks per beacon
constexpr uint16_t HAVE_BITS              = 232;    // one per boat: its mesh id modulo this
constexpr uint8_t  MAX_FRAME_LEN          = 128;

// ---------------------------------------------------------------------------
// Timing
// ---------------------------------------------------------------------------
constexpr uint32_t POS_INTERVAL_S         = 120;
constexpr uint32_t POS_JITTER_S           = 20;
constexpr uint32_t REPLAY_WINDOW_S        = 300;

constexpr uint32_t BEACON_INTERVAL_MS     = 30000;
constexpr uint8_t  BEACON_MISS_LIMIT      = 3;      // 3 missed beacons -> out of range
constexpr uint32_t BEACON_TIMEOUT_MS      = BEACON_MISS_LIMIT * BEACON_INTERVAL_MS + 5000;
constexpr uint32_t LISTED_WINDOW_MS       = 10u * 60u * 1000u;   // land takes turns listing boats; not listed this long -> out of range
constexpr float    BEACON_SNR_MIN_DB      = -9.5f;  // SF9 floor (-12.5 dB) + 3 dB margin
constexpr float    BEACON_SNR_STRONG_DB   = -6.5f;  // below this land may miss us: also ask a neighbour to carry us
constexpr uint32_t RELAY_RECEIPT_WINDOW_MS = 5u * 60u * 1000u;

constexpr uint32_t RELAY_ENTRY_MAX_AGE_MS = 15u * 60u * 1000u;
// How many boats one after another may carry a location: with antennas a metre or
// two above the water, boats reach each other over 4 to 6 km, not as far as land does.
constexpr uint8_t  MAX_STEPS              = 8;      // PACK has room to say up to 14
constexpr uint8_t  RANK_NO_WAY            = MAX_STEPS + 3;
constexpr uint8_t  RELAY_SPARE_AT         = 3;      // neighbours still waiting that are worth another frame
constexpr uint16_t RELAY_SPARE_SLOTS      = 40;     // when at least this many slots are free
constexpr uint8_t  RELAY_MAX_COPIES       = 2;      // times one location is carried, by us or a boat we overhear

// No boat passed our SOS on: send the same frame again this soon, so many times, then this often. The boat turns, a
// wave passes, and someone hears it. Boats that have it already don't repeat it a second time.
constexpr uint32_t SOS_UNHEARD_MS         = 4000;
constexpr uint8_t  SOS_UNHEARD_FAST       = 20;
constexpr uint32_t SOS_UNHEARD_SLOW_MS    = 15000;
constexpr uint32_t SOS_UNHEARD_NEW_MS     = 60000;  // and a new call, which all boats repeat, at least this often
constexpr uint8_t  SOS_WIDE_FROM          = 2;      // calls without an answer before one may be repeated MESH_TTL_MAX times: from the third on

constexpr uint8_t  LBT_MAX_TRIES          = 5;      // listen-before-talk, SOS and control frames
constexpr uint8_t  LBT_MAX_TRIES_REPEAT   = 40;     // others' SOS: rather late than on top of another repeat,
constexpr uint16_t REPEAT_WAIT_MAX_MS     = 10000;  // but no later than this
constexpr uint8_t  LOCATION_DROPS_MAX     = 4;      // locations given up in a row before one goes out whatever the radio hears
constexpr uint16_t LBT_BACKOFF_MIN_MS     = 100;
constexpr uint16_t LBT_BACKOFF_MAX_MS     = 400;

// ---------------------------------------------------------------------------
// Slots: every boat sends its location at a moment of its own.
//
// Time is GPS time cut into 30 s blocks. A block starts with land's window
// (beacon, the locations it has, a repeated SOS answer) and holds 57 boat
// slots of 0.5 s after it.
// A cycle is 1 to 8 blocks; land picks the length by how many boats it knows
// (up to 54 boats: a location every 30 s, 108: 60 s) and says so in the flag bits,
// which boats pass on. A boat's slot is its mesh id modulo the slots in a
// cycle, unless another boat turns out to use that one. SOS, its answers and
// cancels never wait for a slot.
// ---------------------------------------------------------------------------
constexpr uint32_t BLOCK_MS               = 30000;
constexpr uint32_t LAND_WINDOW_MS         = 1500;
constexpr uint32_t BEACON_AT_MS           = 300;    // into the window, so boats whose clocks run late are listening
// Several Pis on land take turns, so that a boat two of them reach hears both. The first keeps the window above. The
// others have one second each at the end of the block, taken from the boats' last slots: 29 s, 28 s and 27 s into it.
// A Pi's turn is its address modulo LAND_TURNS. Boats keep out of the turns of the Pis they hear, and only of those.
constexpr uint8_t  LAND_TURNS             = 4;
constexpr uint32_t LAND_TURN_MS           = 1000;
constexpr uint32_t TURN_BEACON_AT_MS      = 100;    // into such a turn: beacon, map or SOS answer, 850 ms in all
constexpr uint8_t  GATEWAYS_KEPT          = 8;      // land Pis a boat keeps track of
constexpr uint32_t TURN_KEPT_MS           = 10u * 60u * 1000u;   // a Pi not heard for this long: its turn is free for boats
constexpr uint32_t CYCLE_KEPT_MS          = 5u * 60u * 1000u;    // of the Pis heard this lately the longest cycle holds
constexpr uint32_t SLOT_MS                = 500;
constexpr uint32_t SLOT_LEAD_MS           = 20;
constexpr uint16_t SLOTS_PER_BLOCK        = (BLOCK_MS - LAND_WINDOW_MS) / SLOT_MS;   // 57
constexpr uint8_t  CYCLE_CODE_MAX         = 6;
constexpr uint8_t  CYCLE_BLOCKS[CYCLE_CODE_MAX + 1] = {0, 1, 2, 3, 4, 6, 8};   // by code: 30, 60, 90, 120, 180, 240 s
constexpr uint8_t  CYCLE_CODE_DEFAULT     = 4;      // until land or a neighbour has said
constexpr uint16_t BOATS_PER_BLOCK        = 54;     // up to so many boats for each block of the cycle; 3 slots stay free
constexpr uint8_t  LISTEN_IN_TURN_EVERY   = 4;      // a boat whose slot is in a Pi's turn leaves it empty so often, or it would never hear that Pi;
constexpr uint8_t  LISTEN_IN_TURN_BLOCKS  = 12;     // with short cycles once in so many blocks (6 min): the slots it borrows are few
constexpr uint32_t SOS_HUSH_MS            = 2500;   // locations wait this long after a new SOS is heard
constexpr uint32_t SOS_HUSH_EVERY_MS      = 10000;  // but not more often than this

// ---------------------------------------------------------------------------
// Battery / lifecycle
// ---------------------------------------------------------------------------
constexpr uint8_t  LOW_BATT_THRESHOLD_PC  = 10;
constexpr uint8_t  CRITICAL_BATT_PC       = 5;
constexpr uint8_t  BATT_UNKNOWN           = 0xFF;

// ---------------------------------------------------------------------------
// Status light (docs/boatnode-light.md)
// ---------------------------------------------------------------------------
constexpr uint32_t PROOF_MAX_AGE_MS       = 5u * 60u * 1000u;    // "tracked": land has a position no older than this
constexpr uint32_t PROOF_MAX_AGE_BIG_MS   = 10u * 60u * 1000u;   // in fleets so big that a boat sends every 2 minutes or less often
constexpr uint32_t HIGH_IDS_KEPT_MS       = 60u * 60u * 1000u;
constexpr uint32_t SOS_ANSWER_LIGHT_MS    = 60u * 60u * 1000u;   // how long the light says that land has our call
constexpr uint8_t  LIGHT_BATT_LOW_PC      = 20;                  // the app warns at the same figure
constexpr uint8_t  LIGHT_BATT_OK_PC       = 25;
constexpr uint32_t LIGHT_BROWNOUT_MS      = 60u * 60u * 1000u;   // the supply dipped and restarted the board: say "battery low" this long

// ---------------------------------------------------------------------------
// BLE
// ---------------------------------------------------------------------------
constexpr uint8_t  BLE_MAX_CONN           = 4;    // 1 owner + 3 crew

enum SosStatus : uint8_t {
  SOS_RECEIVED   = 0,
  SOS_DISPATCHED = 1,
  SOS_RESOLVED   = 2,
  SOS_FALSEALARM = 3,
};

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
constexpr int8_t   MESH_TX_DBM            = 14;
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
};

// Header flags byte
constexpr uint8_t  FLAG_IN_RANGE          = 0x01;
constexpr uint8_t  FLAG_RELAY_REQ         = 0x02;   // "please pass this on"
constexpr uint8_t  FLAG_JOURNEY           = 0x04;   // own location may be tracked
constexpr uint8_t  FLAG_GPS_FIX           = 0x08;
constexpr uint8_t  FLAG_LOW_BATT          = 0x10;

// Address space
constexpr uint16_t ADDR_BROADCAST         = 0xFFFF;
constexpr uint16_t ADDR_GATEWAY_MIN       = 0xFFF0;   // 0xFFF0..0xFFFE = land gateways
constexpr uint16_t ADDR_BOAT_MAX          = 0xFFEF;
inline bool is_gateway_addr(uint16_t a) { return a >= ADDR_GATEWAY_MIN && a != ADDR_BROADCAST; }

// ---------------------------------------------------------------------------
// Mesh protocol
// ---------------------------------------------------------------------------
constexpr uint8_t  MESH_TTL_DEFAULT       = 4;
constexpr uint8_t  MESH_TTL_MAX           = 6;
constexpr uint8_t  K_SUPPRESS             = 2;      // stay quiet after hearing 2 repeats
constexpr uint16_t JITTER_POS_MIN_MS      = 200;
constexpr uint16_t JITTER_POS_MAX_MS      = 800;
constexpr uint16_t JITTER_SOS_MIN_MS      = 50;
constexpr uint16_t JITTER_SOS_MAX_MS      = 200;
constexpr uint16_t JITTER_ACK_MIN_MS      = 50;
constexpr uint16_t JITTER_ACK_MAX_MS      = 200;
constexpr uint8_t  MAX_INFLIGHT_FWD       = 8;
constexpr uint8_t  DEDUP_CACHE_SIZE       = 64;
constexpr uint8_t  NEARBY_CACHE_SIZE      = 30;
constexpr uint8_t  RELAY_MAX_ENTRIES      = 6;      // neighbours per RELAY frame
constexpr uint8_t  BEACON_MAX_ACKS        = 8;      // direct + relayed acks per beacon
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
constexpr uint8_t  SEND_MISS_LIMIT        = 3;      // 3 own sends not listed -> out of range
constexpr uint32_t SEND_ACK_WINDOW_MS     = 65000;  // a send is "missed" after this long unlisted
constexpr float    BEACON_SNR_MIN_DB      = -9.5f;  // SF9 floor (-12.5 dB) + 3 dB margin
constexpr uint32_t RELAY_RECEIPT_WINDOW_MS = 5u * 60u * 1000u;

constexpr uint32_t RELAY_ENTRY_MAX_AGE_MS = 15u * 60u * 1000u;
constexpr uint32_t RELAY_RESEND_AFTER_MS  = 70000;  // carried but not acked -> carry again
constexpr uint8_t  RELAY_MAX_SENDS        = 3;
constexpr uint8_t  RELAY_EARLY_SEND_AT    = 4;      // pending entries that trigger an early send
constexpr uint32_t RELAY_EARLY_MIN_GAP_MS = 5000;

constexpr uint8_t  LBT_MAX_TRIES          = 5;      // listen-before-talk
constexpr uint16_t LBT_BACKOFF_MIN_MS     = 100;
constexpr uint16_t LBT_BACKOFF_MAX_MS     = 400;

// ---------------------------------------------------------------------------
// Battery / lifecycle
// ---------------------------------------------------------------------------
constexpr uint8_t  LOW_BATT_THRESHOLD_PC  = 10;
constexpr uint8_t  CRITICAL_BATT_PC       = 5;
constexpr uint8_t  BATT_UNKNOWN           = 0xFF;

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

#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/constants.h"

// BoatNode mesh protocol v3: decoded frame view + wire sizes.
//
// Wire format (little-endian, byte-exact, built by mesh/codec.cpp):
//
//   Header, 14 B, every frame:
//     0 magic u8 (0xBA) | 1 ver u8 (0x03) | 2 type u8 | 3 flags u8
//     4 src u16 | 6 seq u16 | 8 ts u32 (unix s, 0 = unknown) | 12 hops u8 | 13 ttl u8
//
//   POS     hdr | lat i32 lon i32 spd u16 hdg u16 batt u8 gw_hops u8 | crc u16      = 30 B
//   RELAY   hdr | own location (14 B, as POS body) | n u8 | n x entry(14 B) | crc  = 31 + 14n B
//           entry = src u16 seq u16 lat i32 lon i32 age u8 (4 s units) batt u8
//   PACK    hdr | lat i32 lon i32 spd u16 hdg u16 | batt and gw_hops u8 | n x packed entry(6 B) | crc
//                                                                                 = 29 + 6n B
//           batt and gw_hops: high nibble battery in steps of 7 %, low nibble hops; 15 = unknown
//           packed entry = src u16, dlat and dlon 12 bits each (from own location, in 1.6e-4 deg,
//           about 18 m), then bits 0-3: hdr.seq - seq, bits 4-6: when in its 30 s it was made, in
//           4 s steps, bit 7: battery low
//   BEACON  hdr | n_direct u8 n_relayed u8 | (n_direct + n_relayed) x {src u16 seq u16} | crc
//                                                                                 = 18 + 4n B
//   HAVE    hdr | 29 B, bit (src % 232) set = land has that boat's location of the last send
//           cycle, the one that ended with seq hdr.seq (a boat's seq is unix time / 30) | crc = 45 B
//   SOS     hdr | lat lon spd hdg batt reason u8 trigger_user u16 | hmac[4] | crc = 36 B
//   ACK     hdr | ack_src u16 ack_seq u16 status u8 | hmac[4] | crc              = 25 B
//   CANCEL  hdr | cancel_seq u16 trigger_user u16 | hmac[4] | crc                = 24 B
//
// CRC16-CCITT covers every byte before it. Relays rewrite it after bumping hops.
// HMAC-SHA256[:4] covers every byte before the hmac with hops and ttl set to 0,
// so a relayed copy still verifies. Only the originator and land check HMACs.

constexpr size_t HDR_LEN        = 14;
constexpr size_t LOC_BODY_LEN   = 14;
constexpr size_t RELAY_ENTRY_LEN = 14;
constexpr size_t POS_LEN        = HDR_LEN + LOC_BODY_LEN + 2;                 // 30
constexpr size_t RELAY_LEN(uint8_t n) { return HDR_LEN + LOC_BODY_LEN + 1 + n * RELAY_ENTRY_LEN + 2; }
constexpr size_t PACK_LEN(uint8_t n) { return HDR_LEN + LOC_BODY_LEN - 1 + n * 6 + 2; }
constexpr size_t BEACON_LEN(uint8_t n) { return HDR_LEN + 2 + n * 4 + 2; }
constexpr size_t HAVE_BYTES     = HAVE_BITS / 8;
constexpr size_t HAVE_LEN       = HDR_LEN + HAVE_BYTES + 2;                   // 45
constexpr size_t SOS_LEN        = HDR_LEN + 16 + 4 + 2;                       // 36
constexpr size_t ACK_LEN        = HDR_LEN + 5 + 4 + 2;                        // 25
constexpr size_t CANCEL_LEN     = HDR_LEN + 4 + 4 + 2;                        // 24

constexpr size_t OFF_HOPS = 12;
constexpr size_t OFF_TTL  = 13;

struct Header {
  uint8_t  type  = 0;
  uint8_t  flags = 0;
  uint16_t src   = 0;
  uint16_t seq   = 0;
  uint32_t ts    = 0;
  uint8_t  hops  = 0;
  uint8_t  ttl   = MESH_TTL_DEFAULT;
};

struct Location {
  int32_t  lat1e7  = 0;      // 0,0 = no fix
  int32_t  lon1e7  = 0;
  uint16_t spd_cms = 0;
  uint16_t hdg_cdeg = 0;
  uint8_t  batt_pc = BATT_UNKNOWN;
  uint8_t  gw_hops = 0xFF;   // steps to land; 0 = in range, 0xFF = unknown (phase 3)
};

struct RelayEntry {
  uint16_t src    = 0;
  uint16_t seq    = 0;
  int32_t  lat1e7 = 0;
  int32_t  lon1e7 = 0;
  uint8_t  age_4s = 0;       // how old the location was when carried, in 4 s units
  uint8_t  batt_pc = BATT_UNKNOWN;
};

struct AckRef {
  uint16_t src = 0;
  uint16_t seq = 0;
};

struct Frame {
  Header   hdr;
  // POS, RELAY and PACK (own), SOS
  Location loc;
  // RELAY, PACK
  uint8_t    n_entries = 0;
  RelayEntry entries[PACK_MAX_ENTRIES > RELAY_MAX_ENTRIES ? PACK_MAX_ENTRIES : RELAY_MAX_ENTRIES];
  // BEACON: acks[0..n_direct) heard directly, acks[n_direct..n_direct+n_relayed) carried by a relay
  uint8_t  n_direct  = 0;
  uint8_t  n_relayed = 0;
  AckRef   acks[BEACON_MAX_ACKS];
  // HAVE
  uint8_t  have[HAVE_BYTES] = {};
  // SOS / CANCEL
  uint8_t  reason       = 0;
  uint16_t trigger_user = 0;
  uint16_t cancel_seq   = 0;
  // ACK
  uint16_t ack_src  = 0;
  uint16_t ack_seq  = 0;
  uint8_t  status   = 0;
};

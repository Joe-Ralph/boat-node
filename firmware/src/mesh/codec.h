#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mesh/packet.h"

// Encode/decode for protocol v3. Pure, portable, unit-tested on the host.

enum DecodeResult : uint8_t {
  DecOk = 0,
  DecTooShort,
  DecBadMagic,
  DecBadType,
  DecBadLength,
  DecBadCrc,
  DecBadHops,
};

// Each encoder writes into out (>= MAX_FRAME_LEN bytes) and returns the length.
size_t encode_pos(const Header& h, const Location& loc, uint8_t* out);
size_t encode_relay(const Header& h, const Location& own,
                    const RelayEntry* entries, uint8_t n, uint8_t* out);
// Can this entry go into a PACK frame with this header of a boat at `own`?
bool   fits_pack(const Header& h, const Location& own, const RelayEntry& e);
size_t encode_pack(const Header& h, const Location& own,
                   const RelayEntry* entries, uint8_t n, uint8_t* out);
size_t encode_beacon(const Header& h, const AckRef* direct, uint8_t n_direct,
                     const AckRef* relayed, uint8_t n_relayed, uint8_t* out);
size_t encode_have(const Header& h, const uint8_t bits[HAVE_BYTES], uint8_t* out);
size_t encode_sos(const uint8_t key[16], const Header& h, const Location& loc,
                  uint8_t reason, uint16_t trigger_user, uint8_t* out);
size_t encode_ack(const uint8_t key[16], const Header& h, uint16_t ack_src,
                  uint16_t ack_seq, uint8_t status, uint8_t* out);
size_t encode_cancel(const uint8_t key[16], const Header& h, uint16_t cancel_seq,
                     uint16_t trigger_user, uint8_t* out);

// Checks magic, version, type, exact length, CRC, hops <= ttl <= MESH_TTL_MAX.
// Does NOT check HMAC (relays have no key) or timestamp freshness.
DecodeResult decode(const uint8_t* buf, size_t len, Frame* out);

// True if this frame type carries an HMAC.
bool is_signed_type(uint8_t type);

// Verify the 4-byte HMAC of an SOS / ACK / CANCEL frame with `key`.
bool verify_signature(const uint8_t key[16], const uint8_t* buf, size_t len);

// For forwarding: hops += 1 and rewrite the CRC in place.
// Returns false (and leaves buf unchanged) if hops would exceed ttl.
bool bump_hops(uint8_t* buf, size_t len);

// Is this frame a call of boat `src`'s SOS `seq`, one of those that an answer from land makes needless to repeat?
// Boats can't check land's signature, so the answer we heard may be forged. Never the third call without an answer or
// a later one (those may travel MESH_TTL_MAX), nor any of a boat with older firmware or without
// the time, whose later calls look like the first.
bool call_answered(const uint8_t* buf, uint16_t src, uint16_t seq);

// Sequence-number comparison that survives 16-bit wrap: a newer than b.
inline bool seq_newer(uint16_t a, uint16_t b) { return (int16_t)(uint16_t)(a - b) > 0; }

#include "mesh/codec.h"
#include "mesh/crc16.h"
#include "mesh/hmac_util.h"
#include <string.h>

namespace {

struct W {
  uint8_t* p; size_t n = 0;
  void u8(uint8_t v)   { p[n++] = v; }
  void u16(uint16_t v) { u8(v & 0xFF); u8(v >> 8); }
  void u32(uint32_t v) { u16(v & 0xFFFF); u16(v >> 16); }
  void i32(int32_t v)  { u32((uint32_t)v); }
};

struct R {
  const uint8_t* p; size_t n = 0;
  uint8_t  u8()  { return p[n++]; }
  uint16_t u16() { uint16_t lo = u8(); return lo | (uint16_t)(u8() << 8); }
  uint32_t u32() { uint32_t lo = u16(); return lo | ((uint32_t)u16() << 16); }
  int32_t  i32() { return (int32_t)u32(); }
};

void put_header(W& w, const Header& h, uint8_t type) {
  w.u8(PKT_MAGIC); w.u8(PKT_VER); w.u8(type); w.u8(h.flags);
  w.u16(h.src); w.u16(h.seq); w.u32(h.ts); w.u8(h.hops); w.u8(h.ttl);
}

void put_loc(W& w, const Location& l) {
  w.i32(l.lat1e7); w.i32(l.lon1e7); w.u16(l.spd_cms); w.u16(l.hdg_cdeg);
  w.u8(l.batt_pc); w.u8(l.gw_hops);
}

Location get_loc(R& r) {
  Location l;
  l.lat1e7 = r.i32(); l.lon1e7 = r.i32(); l.spd_cms = r.u16(); l.hdg_cdeg = r.u16();
  l.batt_pc = r.u8(); l.gw_hops = r.u8();
  return l;
}

size_t finish_crc(W& w) {
  w.u16(crc16_ccitt(w.p, w.n));
  return w.n;
}

// HMAC over bytes [0, len) with hops and ttl zeroed.
void sign_into(const uint8_t key[16], const uint8_t* buf, size_t len, uint8_t out[4]) {
  uint8_t tmp[MAX_FRAME_LEN];
  memcpy(tmp, buf, len);
  tmp[OFF_HOPS] = 0;
  tmp[OFF_TTL]  = 0;
  hmac_sha256_trunc4(key, 16, tmp, len, out);
}

size_t finish_signed(const uint8_t key[16], W& w) {
  uint8_t tag[4];
  sign_into(key, w.p, w.n, tag);
  for (uint8_t b : tag) w.u8(b);
  return finish_crc(w);
}

}  // namespace

size_t encode_pos(const Header& h, const Location& loc, uint8_t* out) {
  W w{out};
  put_header(w, h, PKT_POS);
  put_loc(w, loc);
  return finish_crc(w);
}

size_t encode_relay(const Header& h, const Location& own,
                    const RelayEntry* e, uint8_t n, uint8_t* out) {
  if (n > RELAY_MAX_ENTRIES) n = RELAY_MAX_ENTRIES;
  W w{out};
  put_header(w, h, PKT_RELAY);
  put_loc(w, own);
  w.u8(n);
  for (uint8_t i = 0; i < n; ++i) {
    w.u16(e[i].src); w.u16(e[i].seq); w.i32(e[i].lat1e7); w.i32(e[i].lon1e7);
    w.u8(e[i].age_4s); w.u8(e[i].batt_pc);
  }
  return finish_crc(w);
}

namespace {
constexpr int32_t PACK_UNIT = 1600;                         // 1e-7 deg
int32_t pack_steps(int32_t d) { return (d + (d < 0 ? -PACK_UNIT / 2 : PACK_UNIT / 2)) / PACK_UNIT; }
// Seconds from the start of the 30 s that e.seq names to when e was made, going by its age when we send at ts.
int32_t second_in_block(uint32_t ts, const RelayEntry& e) {
  const uint32_t made = ts - 4u * e.age_4s;
  const int16_t blocks = (int16_t)((uint16_t)(made / 30) - e.seq);
  return blocks * 30 + (int32_t)(made % 30);
}
int32_t sign12(uint32_t v) { return (int32_t)(v << 20) >> 20; }
uint8_t batt_steps(uint8_t pc) { return pc == BATT_UNKNOWN ? 15 : pc / 7 > 14 ? 14 : pc / 7; }
}  // namespace

bool fits_pack(const Header& h, const Location& own, const RelayEntry& e) {
  if ((own.lat1e7 == 0 && own.lon1e7 == 0) || h.ts == 0 || (uint16_t)(h.seq - e.seq) > 15) return false;
  const int32_t s = second_in_block(h.ts, e);
  if (s < -8 || s > 38) return false;                       // its number doesn't follow the time: an older boat
  const int64_t dlat = (int64_t)e.lat1e7 - own.lat1e7, dlon = (int64_t)e.lon1e7 - own.lon1e7;
  const int64_t most = 2047LL * PACK_UNIT;
  return dlat <= most && dlat >= -most && dlon <= most && dlon >= -most;
}

size_t encode_pack(const Header& h, const Location& own,
                   const RelayEntry* e, uint8_t n, uint8_t* out) {
  if (n > PACK_MAX_ENTRIES) n = PACK_MAX_ENTRIES;
  W w{out};
  put_header(w, h, PKT_PACK);
  w.i32(own.lat1e7); w.i32(own.lon1e7); w.u16(own.spd_cms); w.u16(own.hdg_cdeg);
  w.u8((uint8_t)(batt_steps(own.batt_pc) << 4) | (own.gw_hops < 15 ? own.gw_hops : 15));
  for (uint8_t i = 0; i < n; ++i) {
    const uint32_t dlat = (uint32_t)pack_steps(e[i].lat1e7 - own.lat1e7) & 0xFFF, dlon = (uint32_t)pack_steps(e[i].lon1e7 - own.lon1e7) & 0xFFF;
    int32_t s = second_in_block(h.ts, e[i]);
    s = s < 0 ? 0 : s > 29 ? 29 : s;
    const bool low = e[i].batt_pc < LOW_BATT_THRESHOLD_PC;
    w.u16(e[i].src);
    w.u8((uint8_t)dlat); w.u8((uint8_t)(dlat >> 8 | dlon << 4)); w.u8((uint8_t)(dlon >> 4));
    w.u8((uint8_t)(((uint16_t)(h.seq - e[i].seq) & 15) | (s / 4) << 4 | (low ? 0x80 : 0)));
  }
  return finish_crc(w);
}

size_t encode_beacon(const Header& h, const AckRef* d, uint8_t nd,
                     const AckRef* r, uint8_t nr, uint8_t* out) {
  if (nd > BEACON_MAX_ACKS) nd = BEACON_MAX_ACKS;
  if (nd + nr > BEACON_MAX_ACKS) nr = BEACON_MAX_ACKS - nd;
  W w{out};
  put_header(w, h, PKT_BEACON);
  w.u8(nd); w.u8(nr);
  for (uint8_t i = 0; i < nd; ++i) { w.u16(d[i].src); w.u16(d[i].seq); }
  for (uint8_t i = 0; i < nr; ++i) { w.u16(r[i].src); w.u16(r[i].seq); }
  return finish_crc(w);
}

size_t encode_have(const Header& h, const uint8_t bits[HAVE_BYTES], uint8_t* out) {
  W w{out};
  put_header(w, h, PKT_HAVE);
  for (size_t i = 0; i < HAVE_BYTES; ++i) w.u8(bits[i]);
  return finish_crc(w);
}

size_t encode_sos(const uint8_t key[16], const Header& h, const Location& loc,
                  uint8_t reason, uint16_t trigger_user, uint8_t* out) {
  W w{out};
  put_header(w, h, PKT_SOS);
  w.i32(loc.lat1e7); w.i32(loc.lon1e7); w.u16(loc.spd_cms); w.u16(loc.hdg_cdeg);
  w.u8(loc.batt_pc); w.u8(reason); w.u16(trigger_user);
  return finish_signed(key, w);
}

size_t encode_ack(const uint8_t key[16], const Header& h, uint16_t ack_src,
                  uint16_t ack_seq, uint8_t status, uint8_t* out) {
  W w{out};
  put_header(w, h, PKT_ACK);
  w.u16(ack_src); w.u16(ack_seq); w.u8(status);
  return finish_signed(key, w);
}

size_t encode_cancel(const uint8_t key[16], const Header& h, uint16_t cancel_seq,
                     uint16_t trigger_user, uint8_t* out) {
  W w{out};
  put_header(w, h, PKT_CANCEL);
  w.u16(cancel_seq); w.u16(trigger_user);
  return finish_signed(key, w);
}

bool is_signed_type(uint8_t t) { return t == PKT_SOS || t == PKT_ACK || t == PKT_CANCEL; }

DecodeResult decode(const uint8_t* buf, size_t len, Frame* f) {
  if (len < HDR_LEN + 2) return DecTooShort;
  if (len > MAX_FRAME_LEN) return DecBadLength;
  if (buf[0] != PKT_MAGIC || buf[1] != PKT_VER) return DecBadMagic;

  const uint8_t type = buf[2];
  switch (type) {
    case PKT_POS:    if (len != POS_LEN)    return DecBadLength; break;
    case PKT_HAVE:   if (len != HAVE_LEN)   return DecBadLength; break;
    case PKT_SOS:    if (len != SOS_LEN)    return DecBadLength; break;
    case PKT_ACK:    if (len != ACK_LEN)    return DecBadLength; break;
    case PKT_CANCEL: if (len != CANCEL_LEN) return DecBadLength; break;
    case PKT_RELAY: {
      if (len < RELAY_LEN(0)) return DecBadLength;
      const uint8_t n = buf[HDR_LEN + LOC_BODY_LEN];
      if (n > RELAY_MAX_ENTRIES || len != RELAY_LEN(n)) return DecBadLength;
      break;
    }
    case PKT_PACK:
      if (len < PACK_LEN(0) || len > PACK_LEN(PACK_MAX_ENTRIES) || (len - PACK_LEN(0)) % 6 != 0) return DecBadLength;
      break;
    case PKT_BEACON: {
      if (len < BEACON_LEN(0)) return DecBadLength;
      const unsigned n = (unsigned)buf[HDR_LEN] + buf[HDR_LEN + 1];      // not 8 bits: 250 + 10 must not pass as 4
      if (n > BEACON_MAX_ACKS || len != BEACON_LEN(n)) return DecBadLength;
      break;
    }
    default: return DecBadType;
  }

  const uint16_t want = crc16_ccitt(buf, len - 2);
  const uint16_t got  = (uint16_t)(buf[len - 2] | (buf[len - 1] << 8));
  if (want != got) return DecBadCrc;

  *f = Frame{};
  R r{buf};
  r.n = 2;
  f->hdr.type  = r.u8();
  f->hdr.flags = r.u8();
  f->hdr.src   = r.u16();
  f->hdr.seq   = r.u16();
  f->hdr.ts    = r.u32();
  f->hdr.hops  = r.u8();
  f->hdr.ttl   = r.u8();
  if (f->hdr.ttl == 0 || f->hdr.ttl > MESH_TTL_MAX || f->hdr.hops > f->hdr.ttl) return DecBadHops;

  switch (type) {
    case PKT_POS: f->loc = get_loc(r); break;
    case PKT_RELAY:
      f->loc = get_loc(r);
      f->n_entries = r.u8();
      for (uint8_t i = 0; i < f->n_entries; ++i) {
        RelayEntry& e = f->entries[i];
        e.src = r.u16(); e.seq = r.u16(); e.lat1e7 = r.i32(); e.lon1e7 = r.i32();
        e.age_4s = r.u8(); e.batt_pc = r.u8();
      }
      break;
    case PKT_PACK: {
      f->loc.lat1e7 = r.i32(); f->loc.lon1e7 = r.i32(); f->loc.spd_cms = r.u16(); f->loc.hdg_cdeg = r.u16();
      const uint8_t y = r.u8();
      f->loc.batt_pc = (y >> 4) == 15 ? BATT_UNKNOWN : (y >> 4) * 7;
      f->loc.gw_hops = (y & 15) == 15 ? 0xFF : y & 15;
      f->n_entries = (uint8_t)((len - PACK_LEN(0)) / 6);
      for (uint8_t i = 0; i < f->n_entries; ++i) {
        RelayEntry& e = f->entries[i];
        e.src = r.u16();
        const uint32_t d0 = r.u8(), d1 = r.u8(), d2 = r.u8();
        e.lat1e7 = f->loc.lat1e7 + sign12(d0 | (d1 & 15) << 8) * PACK_UNIT;
        e.lon1e7 = f->loc.lon1e7 + sign12(d1 >> 4 | d2 << 4) * PACK_UNIT;
        const uint8_t x = r.u8();
        e.seq = f->hdr.seq - (x & 15);
        // How long before the frame's time was that?
        const int32_t age = ((int16_t)((uint16_t)(f->hdr.ts / 30) - e.seq)) * 30 + (int32_t)(f->hdr.ts % 30) - ((x >> 4 & 7) * 4 + 1);
        e.age_4s = (uint8_t)(age <= 0 ? 0 : age / 4 > 255 ? 255 : age / 4);
        e.batt_pc = x & 0x80 ? LOW_BATT_THRESHOLD_PC / 2 : BATT_UNKNOWN;
      }
      break;
    }
    case PKT_BEACON:
      f->n_direct = r.u8(); f->n_relayed = r.u8();
      for (uint8_t i = 0; i < f->n_direct + f->n_relayed; ++i) {
        f->acks[i].src = r.u16(); f->acks[i].seq = r.u16();
      }
      break;
    case PKT_HAVE:
      for (auto& b : f->have) b = r.u8();
      break;
    case PKT_SOS:
      f->loc.lat1e7 = r.i32(); f->loc.lon1e7 = r.i32();
      f->loc.spd_cms = r.u16(); f->loc.hdg_cdeg = r.u16();
      f->loc.batt_pc = r.u8(); f->reason = r.u8(); f->trigger_user = r.u16();
      break;
    case PKT_ACK:
      f->ack_src = r.u16(); f->ack_seq = r.u16(); f->status = r.u8();
      break;
    case PKT_CANCEL:
      f->cancel_seq = r.u16(); f->trigger_user = r.u16();
      break;
  }
  return DecOk;
}

bool verify_signature(const uint8_t key[16], const uint8_t* buf, size_t len) {
  if (len < HDR_LEN + 6 || len > MAX_FRAME_LEN || !is_signed_type(buf[2])) return false;
  const size_t tag_off = len - 6;
  uint8_t tmp[MAX_FRAME_LEN];
  memcpy(tmp, buf, tag_off);
  tmp[OFF_HOPS] = 0;
  tmp[OFF_TTL]  = 0;
  return hmac_sha256_verify_trunc4(key, 16, tmp, tag_off, buf + tag_off);
}

bool bump_hops(uint8_t* buf, size_t len) {
  if (len < HDR_LEN + 2) return false;
  if ((uint16_t)buf[OFF_HOPS] + 1 > buf[OFF_TTL]) return false;
  buf[OFF_HOPS]++;
  const uint16_t c = crc16_ccitt(buf, len - 2);
  buf[len - 2] = c & 0xFF;
  buf[len - 1] = c >> 8;
  return true;
}

bool call_answered(const uint8_t* buf, uint16_t src, uint16_t seq) {
  const bool has_time = buf[8] | buf[9] | buf[10] | buf[11];
  return buf[2] == PKT_SOS && has_time && (buf[4] | buf[5] << 8) == src && (buf[6] | buf[7] << 8) == seq && buf[OFF_TTL] == MESH_TTL_DEFAULT;
}

// BoatNode mesh protocol v3, TypeScript port of firmware/src/mesh/codec.cpp.
// Pure (Web Crypto only), so it runs under Deno (Supabase) and Node tests.

export const MAGIC = 0xba;
export const VER = 0x03;
export const T = { POS: 1, SOS: 2, ACK: 3, CANCEL: 4, RELAY: 5, BEACON: 6 } as const;
export const FLAG = { IN_RANGE: 1, RELAY_REQ: 2, JOURNEY: 4, GPS_FIX: 8, LOW_BATT: 16 } as const;

const HDR = 14, LOC = 14, ENTRY = 14;
const OFF_HOPS = 12, OFF_TTL = 13;
const LEN = { POS: HDR + LOC + 2, SOS: HDR + 16 + 4 + 2, ACK: HDR + 5 + 4 + 2, CANCEL: HDR + 4 + 4 + 2 };
const relayLen = (n: number) => HDR + LOC + 1 + n * ENTRY + 2;
const beaconLen = (n: number) => HDR + 2 + n * 4 + 2;

export interface Location { lat1e7: number; lon1e7: number; spdCms: number; hdgCdeg: number; batt: number; gwHops: number }
export interface RelayEntry { src: number; seq: number; lat1e7: number; lon1e7: number; age4s: number; batt: number }
export interface Frame {
  type: number; flags: number; src: number; seq: number; ts: number; hops: number; ttl: number;
  loc?: Location; entries: RelayEntry[];
  reason?: number; triggerUser?: number; cancelSeq?: number;
  ackSrc?: number; ackSeq?: number; status?: number;
  raw: Uint8Array;
}

export function crc16(data: Uint8Array, init = 0xffff): number {
  let crc = init;
  for (const b of data) {
    crc ^= b << 8;
    for (let i = 0; i < 8; i++) crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
  }
  return crc;
}

export class DecodeError extends Error {}

function expectedLen(b: Uint8Array): number {
  switch (b[2]) {
    case T.POS: return LEN.POS;
    case T.SOS: return LEN.SOS;
    case T.ACK: return LEN.ACK;
    case T.CANCEL: return LEN.CANCEL;
    case T.RELAY: {
      if (b.length < relayLen(0)) throw new DecodeError("short relay");
      const n = b[HDR + LOC];
      if (n > 6) throw new DecodeError("too many entries");
      return relayLen(n);
    }
    case T.BEACON: {
      if (b.length < beaconLen(0)) throw new DecodeError("short beacon");
      const n = b[HDR] + b[HDR + 1];
      if (n > 8) throw new DecodeError("too many acks");
      return beaconLen(n);
    }
  }
  throw new DecodeError("unknown type");
}

export function decode(b: Uint8Array): Frame {
  if (b.length < HDR + 2 || b.length > 128) throw new DecodeError("bad size");
  if (b[0] !== MAGIC || b[1] !== VER) throw new DecodeError("not v3");
  if (b.length !== expectedLen(b)) throw new DecodeError("bad length");
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
  if (crc16(b.subarray(0, b.length - 2)) !== v.getUint16(b.length - 2, true)) throw new DecodeError("bad crc");

  const f: Frame = {
    type: b[2], flags: b[3], src: v.getUint16(4, true), seq: v.getUint16(6, true),
    ts: v.getUint32(8, true), hops: b[12], ttl: b[13], entries: [], raw: b,
  };
  if (f.ttl === 0 || f.ttl > 6 || f.hops > f.ttl) throw new DecodeError("bad hops");
  const loc = (o: number): Location => ({
    lat1e7: v.getInt32(o, true), lon1e7: v.getInt32(o + 4, true), spdCms: v.getUint16(o + 8, true),
    hdgCdeg: v.getUint16(o + 10, true), batt: b[o + 12], gwHops: b[o + 13],
  });
  let o = HDR;
  switch (f.type) {
    case T.POS: f.loc = loc(o); break;
    case T.RELAY: {
      f.loc = loc(o); o += LOC;
      const n = b[o++];
      for (let i = 0; i < n; i++, o += ENTRY) {
        f.entries.push({ src: v.getUint16(o, true), seq: v.getUint16(o + 2, true), lat1e7: v.getInt32(o + 4, true),
                         lon1e7: v.getInt32(o + 8, true), age4s: b[o + 12], batt: b[o + 13] });
      }
      break;
    }
    case T.SOS:
      f.loc = { lat1e7: v.getInt32(o, true), lon1e7: v.getInt32(o + 4, true), spdCms: v.getUint16(o + 8, true),
                hdgCdeg: v.getUint16(o + 10, true), batt: b[o + 12], gwHops: 0xff };
      f.reason = b[o + 13]; f.triggerUser = v.getUint16(o + 14, true);
      break;
    case T.ACK:
      f.ackSrc = v.getUint16(o, true); f.ackSeq = v.getUint16(o + 2, true); f.status = b[o + 4];
      break;
    case T.CANCEL:
      f.cancelSeq = v.getUint16(o, true); f.triggerUser = v.getUint16(o + 2, true);
      break;
  }
  return f;
}

async function hmac4(key: Uint8Array, data: Uint8Array): Promise<Uint8Array> {
  const k = await crypto.subtle.importKey("raw", key, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return new Uint8Array(await crypto.subtle.sign("HMAC", k, data)).subarray(0, 4);
}

/** HMAC over everything before the tag, with hops and ttl set to 0 (so relayed copies verify). */
export async function verifySignature(key: Uint8Array, raw: Uint8Array): Promise<boolean> {
  if (![T.SOS, T.ACK, T.CANCEL].includes(raw[2] as 2 | 3 | 4) || raw.length < HDR + 6) return false;
  const tagOff = raw.length - 6;
  const msg = raw.slice(0, tagOff);
  msg[OFF_HOPS] = 0; msg[OFF_TTL] = 0;
  const want = await hmac4(key, msg);
  let diff = 0;
  for (let i = 0; i < 4; i++) diff |= want[i] ^ raw[tagOff + i];
  return diff === 0;
}

/** Land's signed answer to an SOS, ready to transmit. */
export async function encodeAck(key: Uint8Array, gwSrc: number, seq: number, ts: number,
                                ackSrc: number, ackSeq: number, status: number): Promise<Uint8Array> {
  const b = new Uint8Array(LEN.ACK);
  const v = new DataView(b.buffer);
  b[0] = MAGIC; b[1] = VER; b[2] = T.ACK; b[3] = 0;
  v.setUint16(4, gwSrc, true); v.setUint16(6, seq & 0xffff, true); v.setUint32(8, ts >>> 0, true);
  b[12] = 0; b[13] = 0;                              // hops/ttl are zero while signing
  v.setUint16(14, ackSrc, true); v.setUint16(16, ackSeq, true); b[18] = status;
  b.set(await hmac4(key, b.subarray(0, 19)), 19);
  b[13] = 4;                                         // ttl
  v.setUint16(23, crc16(b.subarray(0, 23)), true);
  return b;
}

export const hex = {
  toBytes(h: string): Uint8Array {
    if (!/^([0-9a-fA-F]{2})*$/.test(h)) throw new DecodeError("bad hex");
    const out = new Uint8Array(h.length / 2);
    for (let i = 0; i < out.length; i++) out[i] = parseInt(h.substr(i * 2, 2), 16);
    return out;
  },
  fromBytes(b: Uint8Array): string {
    return Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
  },
};

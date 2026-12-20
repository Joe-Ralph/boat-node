// mesh-ingest: what land does with the frames a gateway heard.
//   POS / RELAY  -> locations (own, and neighbours carried by an in-range boat)
//   SOS          -> signature check, sos_signals rows, signed ACK for the gateway to send
//   CANCEL       -> signature check, mark the SOS canceled
// Boat secrets never leave the database except into this function.

import { decode, DecodeError, encodeAck, FLAG, hex, T, verifySignature, type Frame } from "./codec.ts";

export const REPLAY_WINDOW_S = 300;

export interface LocationRow {
  src: number; seq: number; lat: number; lon: number; battery: number | null;
  speed: number | null; heading: number | null; tsDevice: Date | null;
  hops: number; viaSrc: number | null; gateway: string; snr: number | null;
}
export interface SosRow {
  src: number; seq: number; lat: number; lon: number; battery: number | null; reason: number;
  triggerShortId: number; hops: number; gateway: string;
}
export interface Db {
  boatSecret(src: number): Promise<Uint8Array | null>;
  recordLocation(r: LocationRow): Promise<string>;
  ingestSos(r: SosRow): Promise<{ status: string; receivers?: number; ack_status?: number }>;
  cancelSos(src: number, seq: number): Promise<number>;
  gatewaySeen(id: string, src: number, frames: number): Promise<void>;
}

export interface IncomingFrame { raw: string; snr?: number; rssi?: number; rx_at?: number }
export interface Batch { gateway_id: string; gateway_src: number; frames: IncomingFrame[] }
export interface FrameResult { i: number; type?: string; src?: number; seq?: number; result: string; carried?: string[] }
export interface BatchResult { results: FrameResult[]; tx: string[] }

const TYPE_NAME: Record<number, string> = { 1: "pos", 2: "sos", 3: "ack", 4: "cancel", 5: "relay", 6: "beacon" };
const battery = (b: number) => (b === 0xff ? null : b);
const hasPos = (lat1e7: number, lon1e7: number) => !(lat1e7 === 0 && lon1e7 === 0);

export async function handleBatch(db: Db, batch: Batch, nowS = Math.floor(Date.now() / 1000),
                                  ackSeq = () => crypto.getRandomValues(new Uint16Array(1))[0]): Promise<BatchResult> {
  const out: BatchResult = { results: [], tx: [] };
  const gateway = String(batch.gateway_id ?? "unknown").slice(0, 64);
  const gwSrc = Number.isInteger(batch.gateway_src) && batch.gateway_src >= 0xfff0 && batch.gateway_src < 0xffff
    ? batch.gateway_src : 0xfff0;
  const secrets = new Map<number, Uint8Array | null>();
  const secret = async (src: number) => {
    if (!secrets.has(src)) secrets.set(src, await db.boatSecret(src));
    return secrets.get(src)!;
  };
  const frames = Array.isArray(batch.frames) ? batch.frames.slice(0, 200) : [];

  for (let i = 0; i < frames.length; i++) {
    const inF = frames[i];
    let f: Frame;
    try {
      f = decode(hex.toBytes(String(inF.raw ?? "")));
    } catch (e) {
      out.results.push({ i, result: e instanceof DecodeError ? `bad_frame:${e.message}` : "bad_frame" });
      continue;
    }
    const r: FrameResult = { i, type: TYPE_NAME[f.type], src: f.src, seq: f.seq, result: "ignored" };
    out.results.push(r);
    const snr = typeof inF.snr === "number" ? inF.snr : null;
    try {
      switch (f.type) {
        case T.POS:
        case T.RELAY: {
          const l = f.loc!;
          if ((f.flags & FLAG.JOURNEY) && hasPos(l.lat1e7, l.lon1e7)) {
            r.result = await db.recordLocation({
              src: f.src, seq: f.seq, lat: l.lat1e7 / 1e7, lon: l.lon1e7 / 1e7, battery: battery(l.batt),
              speed: l.spdCms / 100, heading: l.hdgCdeg / 100, tsDevice: f.ts ? new Date(f.ts * 1000) : null,
              hops: f.hops, viaSrc: null, gateway, snr,
            });
          } else {
            r.result = "own_position_private";
          }
          if (f.type === T.RELAY) {
            r.carried = [];
            for (const e of f.entries) {
              r.carried.push(hasPos(e.lat1e7, e.lon1e7) ? await db.recordLocation({
                src: e.src, seq: e.seq, lat: e.lat1e7 / 1e7, lon: e.lon1e7 / 1e7, battery: battery(e.batt),
                speed: null, heading: null, tsDevice: f.ts ? new Date((f.ts - e.age4s * 4) * 1000) : null,
                hops: f.hops + 1, viaSrc: f.src, gateway, snr: null,
              }) : "no_position");
            }
          }
          break;
        }
        case T.SOS: {
          const key = await secret(f.src);
          if (!key) { r.result = "unknown_boat"; break; }
          if (!await verifySignature(key, f.raw)) { r.result = "bad_signature"; break; }
          if (f.ts !== 0 && Math.abs(nowS - f.ts) > REPLAY_WINDOW_S) { r.result = "stale"; break; }
          const l = f.loc!;
          const res = await db.ingestSos({
            src: f.src, seq: f.seq, lat: l.lat1e7 / 1e7, lon: l.lon1e7 / 1e7, battery: battery(l.batt),
            reason: f.reason ?? 0, triggerShortId: f.triggerUser ?? 0, hops: f.hops, gateway,
          });
          r.result = res.status;
          if (res.status === "ok" || res.status === "duplicate") {
            const ack = await encodeAck(key, gwSrc, ackSeq(), nowS, f.src, f.seq, res.ack_status ?? 0);
            out.tx.push(hex.fromBytes(ack));
          }
          break;
        }
        case T.CANCEL: {
          const key = await secret(f.src);
          if (!key) { r.result = "unknown_boat"; break; }
          if (!await verifySignature(key, f.raw)) { r.result = "bad_signature"; break; }
          if (f.ts !== 0 && Math.abs(nowS - f.ts) > REPLAY_WINDOW_S) { r.result = "stale"; break; }
          r.result = `canceled:${await db.cancelSos(f.src, f.cancelSeq ?? 0)}`;
          break;
        }
      }
    } catch (_e) {
      r.result = "error";
    }
  }
  await db.gatewaySeen(gateway, gwSrc, frames.length);
  return out;
}

/** Constant-time string compare for the gateway token. */
export function tokenOk(given: string | null, expected: string | undefined): boolean {
  if (!given || !expected) return false;
  const a = new TextEncoder().encode(given), b = new TextEncoder().encode(expected);
  let diff = a.length ^ b.length;
  for (let i = 0; i < Math.max(a.length, b.length); i++) diff |= (a[i] ?? 0) ^ (b[i] ?? 0);
  return diff === 0;
}

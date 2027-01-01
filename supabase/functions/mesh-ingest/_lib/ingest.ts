// mesh-ingest: what land does with the frames a gateway heard.
//   POS / RELAY  -> locations (own, and neighbours carried by an in-range boat)
//   SOS          -> signature check, sos_signals rows, signed ACK for the gateway to send
//   CANCEL       -> signature check, mark the SOS canceled
// Boat secrets never leave the database except into this function.

import { decode, DecodeError, encodeAck, FLAG, hex, T, verifySignature, type Frame } from "./codec.ts";

export const REPLAY_WINDOW_S = 300;
export const LATE_MAX_S = 86400;  // a call that waited longer on a Pi without internet is only logged
const GATEWAY_MIN = 0xfff0;       // land's addresses: 0xFFF0 to 0xFFFE

export interface LocationRow {
  src: number; seq: number; lat: number; lon: number; battery: number | null;
  speed: number | null; heading: number | null; tsDevice: Date | null;
  hops: number; viaSrc: number | null; gateway: string; snr: number | null;
}
export interface SosRow {
  src: number; seq: number; lat: number; lon: number; battery: number | null; reason: number;
  triggerShortId: number; hops: number; gateway: string; sentAt: Date | null;
}
export interface Db {
  boatSecret(src: number): Promise<Uint8Array | null>;
  recordLocation(r: LocationRow): Promise<string>;
  ingestSos(r: SosRow): Promise<{ status: string; receivers?: number; ack_status?: number }>;
  cancelSos(src: number, seq: number, sentAt: Date | null): Promise<number>;
  gatewaySeen(id: string, src: number, frames: number): Promise<void>;
  /** v12: the console's frame log. Optional so older databases keep working. */
  logFrames?(rows: FrameLogRow[]): Promise<void>;
  /** v12: last-seen plus the listener's own stats. */
  gatewayHeartbeat?(id: string, src: number, frames: number, stats: Record<string, unknown> | null): Promise<void>;
  /** v13: who a Pi is, from the SHA-256 of its key. null: the database has no v13 yet. */
  gatewayAuth?(keyHash: string, shared: boolean, id: string): Promise<GatewayAuth | null>;
}
export interface GatewayAuth { ok: boolean; why?: string; auth?: string; id?: string; src?: number | null }

/** One row of the console's frame log (public.mesh_frames). */
export interface FrameLogRow {
  rx_at: string | null; gateway_id: string; kind: string; src: number | null; seq: number | null;
  hops: number | null; ttl: number | null; flags: number | null; ts_device: string | null;
  lat: number | null; lon: number | null; battery: number | null; snr: number | null; rssi: number | null;
  size: number | null; raw: string | null; result: string; via_src: number | null;
  detail: Record<string, unknown> | null;
}

export interface IncomingFrame { raw: string; snr?: number; rssi?: number; rx_at?: number }
export interface Batch {
  gateway_id: string; gateway_src: number; frames: IncomingFrame[];
  /** Listener stats (v0.3+): counters, drops, backlog, version, radio config. */
  stats?: Record<string, unknown>;
}
export interface FrameResult { i: number; type?: string; src?: number; seq?: number; result: string; carried?: string[] }
export interface BatchResult {
  results: FrameResult[]; tx: string[];
  /** For a Pi with a key of its own: who it is, and the number it should use on the radio if the console chose one. */
  gateway?: { id: string; src: number | null };
}

const TYPE_NAME: Record<number, string> = { 1: "pos", 2: "sos", 3: "ack", 4: "cancel", 5: "relay", 6: "beacon" };
const battery = (b: number) => (b === 0xff ? null : b);
const hasPos = (lat1e7: number, lon1e7: number) => !(lat1e7 === 0 && lon1e7 === 0);
const num = (x: unknown) => (typeof x === "number" && Number.isFinite(x) ? x : null);
const iso = (unixS: number | null | undefined) =>
  typeof unixS === "number" && Number.isFinite(unixS) && unixS > 0 ? new Date(unixS * 1000).toISOString() : null;

/** Keep only small, flat stats from the gateway (it is trusted, but the column is shown in the console). */
export function cleanStats(stats: unknown): Record<string, unknown> | null {
  if (!stats || typeof stats !== "object" || Array.isArray(stats)) return null;
  const json = JSON.stringify(stats);
  if (json.length > 8000) return { error: "stats too large" };
  return JSON.parse(json);
}

/**
 * Land's answer to one call. Several Pis can hear the same call and all of them send the answer, so it must be the
 * same bytes whichever Pi asked: then boats know it for one answer, and where two arrive together neither is lost.
 * So it comes from land's first address, and its number and time come from the call and how many half minutes ago the
 * boat made it. (The next half minute's is a new one: boats repeat each answer only once.)
 */
export async function answerTo(key: Uint8Array, f: Frame, status: number, nowS: number): Promise<Uint8Array> {
  const half = f.ts ? Math.max(0, Math.floor((nowS - f.ts) / 30)) : Math.floor(nowS / 30);
  const seed = new TextEncoder().encode(`${f.src}:${f.seq}:${f.ts}:${status}:${half}`);
  const h = new Uint8Array(await crypto.subtle.digest("SHA-256", seed));
  return encodeAck(key, GATEWAY_MIN, h[0] | h[1] << 8, f.ts + half * 30, f.src, f.seq, status);
}

/**
 * Is this a recorded call, sent again by someone else? The call says when it was made. What counts is when a Pi heard it:
 * without internet it can bring it much later. A Pi that heard it before it was made, or hears it in the future, has a
 * wrong clock, which says nothing against the call. (The database takes no call twice, nor one older than the last.)
 */
export function replayed(ts: number, rxAt: number | undefined, nowS: number): boolean {
  if (ts === 0 || Math.abs(nowS - ts) <= REPLAY_WINDOW_S) return false;
  const heard = num(rxAt);
  if (ts > nowS || nowS - ts > LATE_MAX_S || heard === null) return true;
  return heard - ts > REPLAY_WINDOW_S && heard <= nowS + REPLAY_WINDOW_S;
}

/** Could this be a key at all? Says no to noise before anything is read or looked up. */
export const looksLikeKey = (token: string | null, shared: string | undefined): token is string =>
  !!token && (/^bng_[0-9a-f]{48}$/.test(token) || tokenOk(token, shared));

/** Who is posting? The key decides, not what the Pi calls itself. */
export async function authorize(db: Db, token: string | null, shared: string | undefined, claimedId: unknown): Promise<GatewayAuth> {
  if (!looksLikeKey(token, shared)) return { ok: false, why: "unknown_key" };
  const isShared = tokenOk(token, shared);
  const id = String(claimedId ?? "unknown").slice(0, 64);
  const hash = hex.fromBytes(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(token))));
  const known = db.gatewayAuth ? await db.gatewayAuth(hash, isShared, id) : null;
  return known ?? (isShared ? { ok: true, auth: "shared", id, src: null } : { ok: false, why: "unknown_key" });
}

/** `who`: what authorize() found out. Without it the batch is taken at its word. */
export async function handleBatch(db: Db, batch: Batch, nowS = Math.floor(Date.now() / 1000),
                                  who?: GatewayAuth): Promise<BatchResult> {
  const out: BatchResult = { results: [], tx: [] };
  const gateway = String(who?.id ?? batch.gateway_id ?? "unknown").slice(0, 64);
  const gwSrc = Number.isInteger(batch.gateway_src) && batch.gateway_src >= GATEWAY_MIN && batch.gateway_src < 0xffff
    ? batch.gateway_src : GATEWAY_MIN;
  if (who?.auth === "own") out.gateway = { id: gateway, src: who.src ?? null };
  const secrets = new Map<number, Uint8Array | null>();
  const secret = async (src: number) => {
    if (!secrets.has(src)) secrets.set(src, await db.boatSecret(src));
    return secrets.get(src)!;
  };
  const frames = Array.isArray(batch.frames) ? batch.frames.slice(0, 200) : [];
  const log: FrameLogRow[] = [];
  const answers = new Map<string, string>();

  for (let i = 0; i < frames.length; i++) {
    const inF = frames[i];
    let f: Frame;
    const rawHex = String(inF.raw ?? "").slice(0, 512);
    try {
      f = decode(hex.toBytes(String(inF.raw ?? "")));
    } catch (e) {
      const result = e instanceof DecodeError ? `bad_frame:${e.message}` : "bad_frame";
      out.results.push({ i, result });
      log.push({ rx_at: iso(inF.rx_at), gateway_id: gateway, kind: "bad", src: null, seq: null, hops: null,
                 ttl: null, flags: null, ts_device: null, lat: null, lon: null, battery: null,
                 snr: num(inF.snr), rssi: num(inF.rssi), size: Math.floor(rawHex.length / 2), raw: rawHex,
                 result, via_src: null, detail: null });
      continue;
    }
    const r: FrameResult = { i, type: TYPE_NAME[f.type], src: f.src, seq: f.seq, result: "ignored" };
    out.results.push(r);
    const snr = typeof inF.snr === "number" ? inF.snr : null;
    const detail: Record<string, unknown> = {};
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
          if (replayed(f.ts, inF.rx_at, nowS)) { r.result = "stale"; break; }
          if (f.ts && nowS - f.ts > REPLAY_WINDOW_S) detail.late_s = nowS - f.ts;
          const l = f.loc!;
          const res = await db.ingestSos({
            src: f.src, seq: f.seq, lat: l.lat1e7 / 1e7, lon: l.lon1e7 / 1e7, battery: battery(l.batt),
            reason: f.reason ?? 0, triggerShortId: f.triggerUser ?? 0, hops: f.hops, gateway,
            sentAt: f.ts ? new Date(f.ts * 1000) : null,
          });
          r.result = res.status;
          detail.reason = f.reason ?? 0;
          if (f.triggerUser) detail.trigger_user = f.triggerUser;
          if (typeof res.receivers === "number") detail.receivers = res.receivers;
          if (typeof res.ack_status === "number") detail.ack_status = res.ack_status;
          if (res.status === "ok" || res.status === "duplicate") {
            // One for each call: after an outage a Pi brings every repeat of it.
            answers.set(`${f.src}:${f.seq}`, hex.fromBytes(await answerTo(key, f, res.ack_status ?? 0, nowS)));
          }
          break;
        }
        case T.CANCEL: {
          const key = await secret(f.src);
          if (!key) { r.result = "unknown_boat"; break; }
          if (!await verifySignature(key, f.raw)) { r.result = "bad_signature"; break; }
          if (replayed(f.ts, inF.rx_at, nowS)) { r.result = "stale"; break; }
          if (f.ts && nowS - f.ts > REPLAY_WINDOW_S) detail.late_s = nowS - f.ts;
          detail.cancel_seq = f.cancelSeq ?? 0;
          r.result = `canceled:${await db.cancelSos(f.src, f.cancelSeq ?? 0, f.ts ? new Date(f.ts * 1000) : null)}`;
          break;
        }
      }
    } catch (_e) {
      r.result = "error";
    }
    const l = f.loc;
    const pos = l && hasPos(l.lat1e7, l.lon1e7);
    log.push({
      rx_at: iso(inF.rx_at), gateway_id: gateway, kind: TYPE_NAME[f.type] ?? "bad", src: f.src, seq: f.seq,
      hops: f.hops, ttl: f.ttl, flags: f.flags, ts_device: iso(f.ts),
      lat: pos ? l!.lat1e7 / 1e7 : null, lon: pos ? l!.lon1e7 / 1e7 : null, battery: l ? battery(l.batt) : null,
      snr, rssi: num(inF.rssi), size: f.raw.length, raw: rawHex, result: r.result, via_src: null,
      detail: Object.keys(detail).length ? detail : null,
    });
    if (f.type === T.RELAY) {
      f.entries.forEach((e, k) => {
        const epos = hasPos(e.lat1e7, e.lon1e7);
        log.push({
          rx_at: iso(inF.rx_at), gateway_id: gateway, kind: "carried", src: e.src, seq: e.seq, hops: f.hops + 1,
          ttl: null, flags: null, ts_device: f.ts ? iso(f.ts - e.age4s * 4) : null,
          lat: epos ? e.lat1e7 / 1e7 : null, lon: epos ? e.lon1e7 / 1e7 : null, battery: battery(e.batt),
          snr: null, rssi: null, size: null, raw: null, result: r.carried?.[k] ?? "error", via_src: f.src,
          detail: { age_s: e.age4s * 4 },
        });
      });
    }
  }
  out.tx = [...answers.values()];
  // The log is for the console; a failure there must never lose a boat's frame.
  if (db.logFrames && log.length) {
    try { await db.logFrames(log); } catch (_e) { /* logged by the platform */ }
  }
  // Nor may this: `out` carries the answers to SOS calls, and a post that fails is posted again, for ever.
  try {
    if (db.gatewayHeartbeat) await db.gatewayHeartbeat(gateway, gwSrc, frames.length, cleanStats(batch.stats));
    else await db.gatewaySeen(gateway, gwSrc, frames.length);
  } catch (e) {
    console.error("gateway heartbeat failed", gateway, e);
  }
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

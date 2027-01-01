// Run:  node --test _test/      (Node 22.18+, type stripping)   or   deno test --allow-read _test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { decode, encodeAck, hex, T, verifySignature } from "../_lib/codec.ts";
import { authorize, cleanStats, handleBatch, looksLikeKey, tokenOk, type GatewayAuth, type Db, type FrameLogRow, type LocationRow, type SosRow } from "../_lib/ingest.ts";

const FIX = JSON.parse(readFileSync(new URL("../../../../protocol/fixtures/v3_frames.json", import.meta.url), "utf8"));
const F: Record<string, Uint8Array> = Object.fromEntries(
  Object.entries(FIX.frames as Record<string, string>).map(([k, v]) => [k, hex.toBytes(v)]));
const KEY = hex.toBytes(FIX.key_hex);
const NOW = 1766220030;

test("decodes the firmware's frames", () => {
  const r = decode(F.relay_two);
  assert.equal(r.type, T.RELAY);
  assert.deepEqual(r.entries.map((e) => [e.src, e.seq, e.age4s]), [[102, 11, 5], [103, 3, 0]]);
  assert.equal(r.entries[1].lat1e7, -337000000);
  const s = decode(F.sos_hop1);
  assert.deepEqual([s.src, s.seq, s.hops, s.reason, s.triggerUser], [101, 4, 1, 1, 555]);
  assert.throws(() => decode(F.pos_relay_req.subarray(0, 29)));
});

test("signatures: firmware SOS verifies, also after a relay hop; tampered fails", async () => {
  assert.equal(await verifySignature(KEY, F.sos), true);
  assert.equal(await verifySignature(KEY, F.sos_hop1), true);
  assert.equal(await verifySignature(KEY, F.sos_tampered), false);
  assert.equal(await verifySignature(KEY, F.cancel), true);
  assert.equal(await verifySignature(new Uint8Array(16), F.sos), false);
});

test("land's ACK is byte-identical to the firmware's encoder", async () => {
  const ack = await encodeAck(KEY, 0xfff0, 9, 1766220025, 101, 4, 0);
  assert.equal(hex.fromBytes(ack), hex.fromBytes(F.ack));
  assert.equal(await verifySignature(KEY, ack), true);
});

class MockDb implements Db {
  locations: LocationRow[] = [];
  sos: SosRow[] = [];
  cancels: Array<[number, number]> = [];
  seen: Array<[string, number, number]> = [];
  sosStatus = "ok";
  async boatSecret(src: number) { return src === 101 ? KEY : null; }
  async recordLocation(r: LocationRow) { this.locations.push(r); return "ok"; }
  async ingestSos(r: SosRow) { this.sos.push(r); return { status: this.sosStatus, receivers: 2, ack_status: 0 }; }
  async cancelSos(src: number, seq: number) { this.cancels.push([src, seq]); return 2; }
  async gatewaySeen(id: string, src: number, n: number) { this.seen.push([id, src, n]); }
}

const batch = (...names: string[]) => ({
  gateway_id: "harbour-1", gateway_src: 0xfff0,
  frames: names.map((n) => ({ raw: hex.fromBytes(F[n]), snr: 6.5, rssi: -80 })),
});

test("relay: own location and carried neighbours recorded, carrier noted", async () => {
  const db = new MockDb();
  const out = await handleBatch(db, batch("relay_two"), NOW);
  assert.deepEqual(db.locations.map((l) => [l.src, l.seq, l.viaSrc, l.hops]), [[100, 41, null, 0], [102, 11, 100, 1], [103, 3, 100, 1]]);
  assert.equal(db.locations[1].tsDevice!.getTime(), (1766220010 - 20) * 1000);   // age 5 x 4 s
  assert.equal(db.locations[2].lat, -33.7);
  assert.equal(db.locations[2].battery, null);                                    // 0xFF = unknown
  assert.deepEqual(out.tx, []);
  assert.deepEqual(db.seen, [["harbour-1", 0xfff0, 1]]);
});

test("boat off a journey: its own position stays private, neighbours still recorded", async () => {
  const db = new MockDb();
  const out = await handleBatch(db, batch("relay_off_journey"), NOW);
  assert.equal(out.results[0].result, "own_position_private");
  assert.deepEqual(db.locations.map((l) => l.src), [102]);
});

test("SOS: verified, stored, and a signed ACK comes back for the gateway", async () => {
  const db = new MockDb();
  const out = await handleBatch(db, batch("sos_hop1"), NOW);
  assert.equal(out.results[0].result, "ok");
  assert.deepEqual([db.sos[0].src, db.sos[0].seq, db.sos[0].hops, db.sos[0].triggerShortId], [101, 4, 1, 555]);
  assert.equal(out.tx.length, 1);
  const ack = decode(hex.toBytes(out.tx[0]));
  assert.deepEqual([ack.type, ack.src, ack.ackSrc, ack.ackSeq, ack.hops, ack.ttl], [T.ACK, 0xfff0, 101, 4, 0, 4]);
  assert.equal(await verifySignature(KEY, hex.toBytes(out.tx[0])), true);
});

test("SOS retry still gets an ACK (boat may have missed the first)", async () => {
  const db = new MockDb();
  db.sosStatus = "duplicate";
  const out = await handleBatch(db, batch("sos"), NOW);
  assert.equal(out.tx.length, 1);
});

test("SOS: tampered, unknown boat, stale, replayed seq -> no ACK", async () => {
  const db = new MockDb();
  let out = await handleBatch(db, batch("sos_tampered"), NOW);
  assert.equal(out.results[0].result, "bad_signature");
  out = await handleBatch(db, batch("sos"), NOW + 3600);
  assert.equal(out.results[0].result, "stale");
  db.sosStatus = "seq_regress";
  out = await handleBatch(db, batch("sos"), NOW);
  assert.equal(out.results[0].result, "seq_regress");
  assert.deepEqual(out.tx, []);
  const other = { ...batch("sos") };
  const raw = F.sos.slice(); raw[4] = 0x99;                      // different boat id, bad CRC
  other.frames = [{ raw: hex.fromBytes(raw) } as never];
  out = await handleBatch(db, other, NOW);
  assert.match(out.results[0].result, /^bad_frame/);
});

test("SOS that waited on a Pi without internet: what counts is when it was heard", async () => {
  const late = async (rxAt: unknown, now: number, name = "sos") => {
    const db = new MockDb(), b = batch(name);
    Object.assign(b.frames[0], { rx_at: rxAt });
    const out = await handleBatch(db, b, now);
    return [out.results[0].result, out.tx.length, db.sos[0]?.sentAt?.getTime() ?? null];
  };
  const made = decode(F.sos).ts, kept = ["ok", 1, made * 1000], no = ["stale", 0, null];
  assert.deepEqual(await late(made + 2, made + 3600), kept);
  assert.deepEqual(await late(made - 90000, made + 3600), kept);            // that Pi's clock was behind: nobody hears a call before it is made
  assert.deepEqual(await late(made + 3590, made + 3600), no);               // heard an hour after it was made: a recording
  assert.deepEqual(await late(undefined, made + 3600), no);
  assert.deepEqual(await late("soon", made + 3600), no);
  assert.deepEqual(await late(made + 9e6, made + 3600), kept);              // nor in the future
  assert.deepEqual(await late(made + 2, made + 2 * 86400), no);             // too old to send anyone
  assert.deepEqual(await late(made - 3600, made - 3600), no);               // made in the future
  const cancel = decode(F.cancel).ts;
  assert.equal((await late(cancel + 2, cancel + 3600, "cancel"))[0], "canceled:2");    // or the late call would stay open
});

test("many repeats of one call in a batch get one answer", async () => {
  const db = new MockDb();
  const out = await handleBatch(db, batch("sos", "sos_hop1", "sos"), NOW);
  assert.equal(db.sos.length, 3);
  assert.equal(out.tx.length, 1);
});

test("cancel verified and applied", async () => {
  const db = new MockDb();
  const out = await handleBatch(db, batch("cancel"), NOW);
  assert.equal(out.results[0].result, "canceled:2");
  assert.deepEqual(db.cancels, [[101, 4]]);
});

test("beacons and acks from other gateways are ignored; junk doesn't stop the batch", async () => {
  const db = new MockDb();
  const b = batch("beacon", "ack", "pos_relay_req");
  b.frames.unshift({ raw: "zz" } as never);
  const out = await handleBatch(db, b, NOW);
  assert.deepEqual(out.results.map((r) => r.result), ["bad_frame:bad hex", "ignored", "ignored", "ok"]);
});

test("gateway token compare", () => {
  assert.equal(tokenOk("abc", "abc"), true);
  assert.equal(tokenOk("abd", "abc"), false);
  assert.equal(tokenOk("ab", "abc"), false);
  assert.equal(tokenOk(null, "abc"), false);
  assert.equal(tokenOk("abc", undefined), false);
});

// ---- v12: the console's frame log and the gateway heartbeat --------------------------------
class LoggingDb extends MockDb {
  logged: FrameLogRow[] = [];
  beats: Array<[string, number, number, Record<string, unknown> | null]> = [];
  failLog = false;
  async logFrames(rows: FrameLogRow[]) { if (this.failLog) throw new Error("db down"); this.logged.push(...rows); }
  async gatewayHeartbeat(id: string, src: number, n: number, stats: Record<string, unknown> | null) {
    this.beats.push([id, src, n, stats]);
  }
}

test("frame log: every frame, rejected and undecodable ones too, with what land did", async () => {
  const db = new LoggingDb();
  const b = batch("relay_off_journey", "sos_tampered");
  b.frames.push({ raw: "ba03ff", snr: -12, rssi: -124, rx_at: NOW } as never);
  await handleBatch(db, b, NOW);
  assert.deepEqual(db.logged.map((r) => [r.kind, r.src, r.result]), [
    ["relay", 100, "own_position_private"], ["carried", 102, "ok"],
    ["sos", 101, "bad_signature"], ["bad", null, "bad_frame:bad size"],
  ]);
  const own = db.logged[0];
  assert.equal(own.flags! & 4, 0);                       // journey flag off is visible to the console
  assert.equal(own.snr, 6.5); assert.equal(own.rssi, -80);
  assert.equal(own.raw, hex.fromBytes(F.relay_off_journey));
  const carried = db.logged[1];
  assert.deepEqual([carried.via_src, carried.hops, carried.raw], [100, own.hops! + 1, null]);
  assert.equal(db.logged[3].rx_at, new Date(NOW * 1000).toISOString());
  assert.deepEqual(db.seen, []);                         // heartbeat used instead of gatewaySeen
  assert.deepEqual(db.beats, [["harbour-1", 0xfff0, 3, null]]);
});

test("frame log: SOS keeps reason, receivers and land's answer status", async () => {
  const db = new LoggingDb();
  await handleBatch(db, batch("sos_hop1"), NOW);
  assert.deepEqual(db.logged[0].detail, { reason: 1, trigger_user: 555, receivers: 2, ack_status: 0 });
  assert.equal(db.logged[0].result, "ok");
});

test("heartbeat: empty batch with stats, oversized stats refused", async () => {
  const db = new LoggingDb();
  const stats = { version: "0.3.0", rx: 12, drops: { wrong_channel: 3 }, spool_pending: 0 };
  const out = await handleBatch(db, { gateway_id: "harbour-1", gateway_src: 0xfff0, frames: [], stats }, NOW);
  assert.deepEqual(out, { results: [], tx: [] });
  assert.deepEqual(db.beats[0], ["harbour-1", 0xfff0, 0, stats]);
  assert.deepEqual(cleanStats({ big: "x".repeat(9000) }), { error: "stats too large" });
  assert.equal(cleanStats([1, 2]), null);
});

test("frame log failure never loses a boat's frame or its ACK", async () => {
  const db = new LoggingDb();
  db.failLog = true;
  const out = await handleBatch(db, batch("sos"), NOW);
  assert.equal(out.results[0].result, "ok");
  assert.equal(out.tx.length, 1);
});

test("every Pi that heard a call gets the same answer, byte for byte", async () => {
  const from = async (id: string, src: number, frame: string, at: number, status = 0) => {
    const db = new MockDb();
    db.ingestSos = async () => ({ status: "duplicate", ack_status: status });
    return (await handleBatch(db, { ...batch(frame), gateway_id: id, gateway_src: src }, at)).tx[0];
  };
  const SENT = decode(F.sos).ts;
  const a = await from("harbour-1", 0xfff0, "sos", NOW);
  assert.equal(await from("kovalam-1", 0xfff1, "sos_hop1", NOW + 3), a);        // came another way, a little later
  assert.equal(await from("kovalam-1", 0xfff1, "sos", SENT), await from("harbour-1", 0xfff0, "sos", SENT + 29));   // wherever the clock's half minute ends
  assert.notEqual(await from("harbour-1", 0xfff0, "sos", NOW + 30), a);         // the boat still calls: an answer it hasn't had
  assert.notEqual(await from("harbour-1", 0xfff0, "sos", NOW, 1), a);           // help is on its way: a new answer
  assert.equal(await verifySignature(KEY, hex.toBytes(a)), true);
  const twice = await handleBatch(new MockDb(), batch("sos", "sos_hop1"), NOW);
  assert.equal(twice.tx.length, 1);
});

test("a heartbeat that fails loses neither frames nor the answer", async () => {
  const db = new LoggingDb();
  db.gatewayHeartbeat = async () => { throw new Error("duplicate key value violates unique constraint"); };
  const error = console.error; console.error = () => {};
  const out = await handleBatch(db, batch("sos"), NOW);
  console.error = error;
  assert.equal(out.tx.length, 1);
});

const OWN = "bng_" + "0123456789abcdef".repeat(3);
class KeyDb extends MockDb {
  asked: unknown[] = [];
  answer: GatewayAuth | null = { ok: true, auth: "own", id: "kovalam-1", src: 0xfff1 };
  async gatewayAuth(...a: [string, boolean, string]) { this.asked.push(a); return this.answer; }
}

test("own key: the database says who it is, and the batch counts for that Pi", async () => {
  const db = new KeyDb();
  const who = await authorize(db, OWN, "shared-key", "harbour-1");
  assert.deepEqual((db.asked[0] as unknown[]).slice(1), [false, "harbour-1"]);
  assert.match((db.asked[0] as string[])[0], /^[0-9a-f]{64}$/);                 // its hash goes out, not the key
  const out = await handleBatch(db, batch("relay_two"), NOW, who);              // the batch says harbour-1
  assert.equal(db.locations[0].gateway, "kovalam-1");
  assert.equal(db.seen[0][0], "kovalam-1");
  assert.deepEqual(out.gateway, { id: "kovalam-1", src: 0xfff1 });
});

test("keys: noise is turned away unasked; the shared one works before v13", async () => {
  const db = new KeyDb();
  for (const bad of [null, "", "shared-kex", "bng_short", OWN + "0"]) {
    assert.equal(looksLikeKey(bad, "shared-key"), false);
    assert.equal((await authorize(db, bad, "shared-key", "x")).ok, false);
  }
  assert.equal(looksLikeKey("", ""), false);
  assert.equal(looksLikeKey(OWN, undefined), true);                             // no shared key set at all
  assert.deepEqual(db.asked, []);
  db.answer = null;                                                             // v13 not applied yet
  assert.deepEqual(await authorize(db, "shared-key", "shared-key", "harbour-1"), { ok: true, auth: "shared", id: "harbour-1", src: null });
  assert.equal((await authorize(db, OWN, "shared-key", "harbour-1")).ok, false);
  db.answer = { ok: false, why: "has_own_key" };
  assert.equal((await authorize(db, "shared-key", "shared-key", "kovalam-1")).why, "has_own_key");
  assert.equal((await handleBatch(db, batch("sos"), NOW, { ok: true, auth: "shared", id: "harbour-1", src: null })).gateway, undefined);
});

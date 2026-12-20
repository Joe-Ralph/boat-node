// Run:  node --test _test/      (Node 22.18+, type stripping)   or   deno test --allow-read _test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { decode, encodeAck, hex, T, verifySignature } from "../_lib/codec.ts";
import { handleBatch, tokenOk, type Db, type LocationRow, type SosRow } from "../_lib/ingest.ts";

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
  const out = await handleBatch(db, batch("sos_hop1"), NOW, () => 77);
  assert.equal(out.results[0].result, "ok");
  assert.deepEqual([db.sos[0].src, db.sos[0].seq, db.sos[0].hops, db.sos[0].triggerShortId], [101, 4, 1, 555]);
  assert.equal(out.tx.length, 1);
  const ack = decode(hex.toBytes(out.tx[0]));
  assert.deepEqual([ack.type, ack.src, ack.seq, ack.ackSrc, ack.ackSeq, ack.hops, ack.ttl], [T.ACK, 0xfff0, 77, 101, 4, 0, 4]);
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

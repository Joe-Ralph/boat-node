// Optional: runs mesh-ingest against a real Postgres with migrations v1..v11
// applied, calling the same SQL functions (by the same parameter names) that
// _lib/db.ts calls through supabase-js. Skipped unless MESH_PSQL is set, e.g.
//   MESH_PSQL="psql -h /tmp/pg -p 54329 -U postgres -d sb" node --test _test/pg_integration.test.ts
// Expects boats with mesh_src_id 101 (bench key) and 102 provisioned, as in
// backend's v11 smoke test.
import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { hex } from "../_lib/codec.ts";
import { handleBatch, type Db } from "../_lib/ingest.ts";

const PSQL = process.env.MESH_PSQL;
const FIX = JSON.parse(readFileSync(new URL("../../../../protocol/fixtures/v3_frames.json", import.meta.url), "utf8"));

function q(sql: string): string {
  const [cmd, ...args] = PSQL!.split(/\s+/);
  return execFileSync(cmd, [...args, "-At", "-v", "ON_ERROR_STOP=1", "-c", sql], { encoding: "utf8" }).trim();
}
const lit = (v: unknown) => v === null || v === undefined ? "null"
  : typeof v === "number" ? String(v) : `'${String(v).replace(/'/g, "''")}'`;
const call = (fn: string, args: Record<string, unknown>) =>
  q(`select public.${fn}(${Object.entries(args).map(([k, v]) => `${k} => ${lit(v)}`).join(", ")})`);

const pgDb: Db = {
  async boatSecret(src) { const h = call("mesh_boat_secret", { p_src: src }); return h ? hex.toBytes(h) : null; },
  async recordLocation(r) {
    return call("mesh_record_location", {
      p_src: r.src, p_seq: r.seq, p_lat: r.lat, p_lon: r.lon, p_battery: r.battery, p_speed: r.speed,
      p_heading: r.heading, p_ts_device: r.tsDevice?.toISOString() ?? null, p_hops: r.hops,
      p_via_src: r.viaSrc, p_gateway: r.gateway, p_snr: r.snr,
    });
  },
  async ingestSos(r) {
    return JSON.parse(call("mesh_ingest_sos", {
      p_src: r.src, p_seq: r.seq, p_lat: r.lat, p_lon: r.lon, p_battery: r.battery, p_reason: r.reason,
      p_trigger_short_id: r.triggerShortId, p_hops: r.hops, p_gateway: r.gateway,
    }));
  },
  async cancelSos(src, seq) { return Number(call("mesh_cancel_sos", { p_src: src, p_cancel_seq: seq })); },
  async gatewaySeen(id, src, n) { call("mesh_gateway_seen", { p_id: id, p_src: src, p_frames: n }); },
  // v12
  async logFrames(rows) { call("mesh_log_frames", { p_frames: JSON.stringify(rows) }); },
  async gatewayHeartbeat(id, src, n, stats) {
    call("mesh_gateway_heartbeat", { p_id: id, p_src: src, p_frames: n, p_stats: stats ? JSON.stringify(stats) : null });
  },
};

test("end to end against Postgres", { skip: !PSQL }, async () => {
  const frames = (names: string[]) => ({ gateway_id: "itest", gateway_src: 0xfff0,
    frames: names.map((n) => ({ raw: FIX.frames[n], snr: 5 })) });
  // frame timestamps are fixed; pretend "now" is when they were made
  const now = 1766220030;
  const out = await handleBatch(pgDb, frames(["pos_relay_req", "relay_two", "sos_hop1", "cancel"]), now, () => 5);
  assert.deepEqual(out.results.map((r) => r.result), ["ok", "unknown_boat", "ok", "canceled:2"]);
  assert.deepEqual(out.results[1].carried, ["ok", "unknown_boat"]);    // boat 102 known, 103 not
  assert.equal(out.tx.length, 1);
  assert.equal(q("select count(*) from public.boat_logs where via_mesh_src = 100 and source = 'mesh'"), "1");
});

test("v12: frame log and heartbeat land in Postgres", { skip: !PSQL }, async () => {
  const now = 1766220030;
  await handleBatch(pgDb, { gateway_id: "itest2", gateway_src: 0xfff1, stats: { version: "0.3.0", spool_pending: 4 },
    frames: [{ raw: FIX.frames.relay_two, snr: 3, rssi: -99, rx_at: now }, { raw: "ba03", snr: -12 }] }, now, () => 5);
  assert.equal(q("select string_agg(kind || ':' || coalesce(src::text, '-') || ':' || result, ',' order by id) from public.mesh_frames where gateway_id = 'itest2'"),
    "relay:100:unknown_boat,carried:102:duplicate,carried:103:unknown_boat,bad:-:bad_frame:bad size");
  assert.equal(q("select count(*) from public.mesh_frames where gateway_id = 'itest2' and boat_id is not null"), "1");
  assert.equal(q("select spool_pending || '/' || listener_version from public.mesh_gateways where id = 'itest2'"), "4/0.3.0");
});

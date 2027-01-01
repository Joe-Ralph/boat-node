// Supabase-backed Db for mesh-ingest. Uses the service role: the v11
// functions are executable by service_role only.
import { createClient } from "jsr:@supabase/supabase-js@2";
import type { Db, GatewayAuth } from "./ingest.ts";
import { hex } from "./codec.ts";

export function makeDb(): Db {
  const sb = createClient(Deno.env.get("SUPABASE_URL")!, Deno.env.get("SUPABASE_SERVICE_ROLE_KEY")!, {
    auth: { persistSession: false },
  });
  const rpc = async <T>(fn: string, args: Record<string, unknown>): Promise<T> => {
    const { data, error } = await sb.rpc(fn, args);
    if (error) throw error;
    return data as T;
  };
  // v15 takes the time a call was sent. PGRST202: it isn't applied yet, then without it.
  const withTime = async <T>(fn: string, args: Record<string, unknown>, sentAt: Date | null): Promise<T> => {
    const { data, error } = await sb.rpc(fn, { ...args, p_sent_at: sentAt?.toISOString() ?? null });
    if (error?.code === "PGRST202") return rpc<T>(fn, args);
    if (error) throw error;
    return data as T;
  };
  return {
    async boatSecret(src) {
      const h = await rpc<string | null>("mesh_boat_secret", { p_src: src });
      return h ? hex.toBytes(h) : null;
    },
    recordLocation: (r) => rpc<string>("mesh_record_location", {
      p_src: r.src, p_seq: r.seq, p_lat: r.lat, p_lon: r.lon, p_battery: r.battery,
      p_speed: r.speed, p_heading: r.heading, p_ts_device: r.tsDevice?.toISOString() ?? null,
      p_hops: r.hops, p_via_src: r.viaSrc, p_gateway: r.gateway, p_snr: r.snr,
    }),
    ingestSos: (r) => withTime("mesh_ingest_sos", {
      p_src: r.src, p_seq: r.seq, p_lat: r.lat, p_lon: r.lon, p_battery: r.battery, p_reason: r.reason,
      p_trigger_short_id: r.triggerShortId, p_hops: r.hops, p_gateway: r.gateway,
    }, r.sentAt),
    cancelSos: (src, seq, sentAt) => withTime<number>("mesh_cancel_sos", { p_src: src, p_cancel_seq: seq }, sentAt),
    async gatewaySeen(id, src, frames) {
      await rpc("mesh_gateway_seen", { p_id: id, p_src: src, p_frames: frames });
    },
    // v12 (schema v12 applied): frame log + heartbeat with the listener's stats.
    async logFrames(rows) {
      await rpc("mesh_log_frames", { p_frames: rows });
    },
    async gatewayHeartbeat(id, src, frames, stats) {
      await rpc("mesh_gateway_heartbeat", { p_id: id, p_src: src, p_frames: frames, p_stats: stats });
    },
    // v13: a key for each Pi. PGRST202: the function isn't there, so v13 isn't applied yet and only the shared key counts.
    async gatewayAuth(keyHash, shared, id) {
      const { data, error } = await sb.rpc("mesh_gateway_auth", { p_key_hash: keyHash, p_shared: shared, p_id: id });
      if (error?.code === "PGRST202") return null;
      if (error) throw error;
      return data as GatewayAuth;
    },
  };
}

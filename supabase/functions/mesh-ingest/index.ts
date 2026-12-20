// POST /functions/v1/mesh-ingest   (deploy with --no-verify-jwt; the gateway
// authenticates with the x-gateway-token header = secret MESH_GATEWAY_TOKEN)
//
// Body: { gateway_id, gateway_src, frames: [{ raw: hex, snr, rssi, rx_at }] }
// Reply: { results: [...], tx: [hex frames for the gateway to transmit] }
import { handleBatch, tokenOk, type Batch } from "./_lib/ingest.ts";
import { makeDb } from "./_lib/db.ts";

const db = makeDb();

Deno.serve(async (req) => {
  if (req.method !== "POST") return new Response("method not allowed", { status: 405 });
  if (!tokenOk(req.headers.get("x-gateway-token"), Deno.env.get("MESH_GATEWAY_TOKEN"))) {
    return new Response("unauthorized", { status: 401 });
  }
  let batch: Batch;
  try {
    batch = await req.json();
  } catch {
    return new Response("bad json", { status: 400 });
  }
  const out = await handleBatch(db, batch);
  return new Response(JSON.stringify(out), { headers: { "content-type": "application/json" } });
});

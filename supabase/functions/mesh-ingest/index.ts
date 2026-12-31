// POST /functions/v1/mesh-ingest   (deploy with --no-verify-jwt; the gateway
// authenticates with the x-gateway-token header: its own key from the console,
// or the key all Pis share, secret MESH_GATEWAY_TOKEN, while that is allowed)
//
// Body: { gateway_id, gateway_src, frames: [{ raw: hex, snr, rssi, rx_at }] }
// Reply: { results: [...], tx: [hex frames for the gateway to transmit], gateway?: { id, src } }
import { authorize, handleBatch, looksLikeKey, type Batch } from "./_lib/ingest.ts";
import { makeDb } from "./_lib/db.ts";

const db = makeDb();

Deno.serve(async (req) => {
  if (req.method !== "POST") return new Response("method not allowed", { status: 405 });
  const token = req.headers.get("x-gateway-token");
  const shared = Deno.env.get("MESH_GATEWAY_TOKEN");
  if (!looksLikeKey(token, shared)) return new Response("unauthorized", { status: 401 });
  let batch: Batch;
  try {
    batch = await req.json();
  } catch {
    return new Response("bad json", { status: 400 });
  }
  if (!batch || typeof batch !== "object") return new Response("bad json", { status: 400 });
  let who;
  try {
    who = await authorize(db, token, shared, batch.gateway_id);
  } catch (e) {
    console.error("could not check the key", e);
    return new Response("try again", { status: 503 });      // the Pi keeps its frames and does
  }
  if (!who.ok) return new Response(`unauthorized: ${who.why}`, { status: 401 });
  const out = await handleBatch(db, batch, undefined, who);
  return new Response(JSON.stringify(out), { headers: { "content-type": "application/json" } });
});

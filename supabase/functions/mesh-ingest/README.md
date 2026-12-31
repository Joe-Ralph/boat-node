# mesh-ingest (Supabase Edge function)

Receives what the land gateway heard and returns frames for it to send.

- Location / relay bundles -> `boat_logs` + `boat_live_locations` (who carried it,
  hops, gateway and SNR are kept). A boat's own position is only stored when its
  journey flag is on.
- SOS -> signature checked with the boat's secret (hops/ttl excluded, so relayed
  copies verify), replay window 5 min, then `sos_signals` rows for the nearest
  boats' owners and the village's land users/admins. The reply carries land's
  signed answer; a retry of the same SOS gets the answer again.
- Cancel -> signature checked, the SOS rows marked `canceled`.
- Every frame (also rejected and undecodable ones, and each location carried in a
  relay frame) -> `mesh_frames`, with what land did with it, for the admin console
  (schema v12). A failure writing this log never loses the frame itself.
- The gateway's stats in the batch (`stats`) and empty batches (heartbeats) ->
  `mesh_gateways` (schema v12). Without v12 applied, deploy the previous version.

## Deploy

```
psql "$DB_URL" -f backend/migrations/supabase_schema-v11.sql
psql "$DB_URL" -f backend/migrations/supabase_schema-v12.sql
supabase secrets set MESH_GATEWAY_TOKEN=<long random string, same as the Pi's>
supabase functions deploy mesh-ingest --no-verify-jwt
```

`--no-verify-jwt` because the gateway authenticates with the `x-gateway-token`
header, not a user login. Boats need a mesh id + secret in `boats` first:
`firmware/tools/provision_boat.py`.

## Tests

```
cd supabase/functions/mesh-ingest
node --test _test/ingest.test.ts              # Node 22.18+, or: deno test --allow-read _test/
backend/tests/run_local.sh                     # throwaway Postgres, v1..v12, SQL + this integration test
```

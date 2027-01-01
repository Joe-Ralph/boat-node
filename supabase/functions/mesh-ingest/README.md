# mesh-ingest (Supabase Edge function)

Receives what the land gateway heard and returns frames for it to send.

- Location / relay bundles -> `boat_logs` + `boat_live_locations` (who carried it,
  hops, gateway and SNR are kept). A boat's own position is only stored when its
  journey flag is on.
- SOS -> signature checked with the boat's secret (hops/ttl excluded, so relayed
  copies verify), not a recording (a Pi heard it at most 5 min after it was made; it may reach land up to a day later), then `sos_signals` rows for the nearest
  boats' owners and the village's land users/admins. The reply carries land's
  signed answer; a retry of the same SOS gets the answer again.
- Cancel -> signature checked, the SOS rows marked `canceled`. It is remembered: another Pi can bring the call after it (schema v15).
- Every frame (also rejected and undecodable ones, and each location carried in a
  relay frame) -> `mesh_frames`, with what land did with it, for the admin console
  (schema v12). A failure writing this log never loses the frame itself.
- The gateway's stats in the batch (`stats`) and empty batches (heartbeats) ->
  `mesh_gateways` (schema v12). Without v12 applied, deploy the previous version.
- Each Pi signs in with a key of its own (schema v13). The database has only its SHA-256. With its own key a
  Pi can report only as itself, whatever id it sends. The shared `MESH_GATEWAY_TOKEN` goes on working for
  Pis that have never used a key of their own, until a super admin turns it off in the console.
- Several Pis that hear the same SOS get the same answer, byte for byte, so boats take the copies for one.

## Deploy

```
psql "$DB_URL" -f backend/migrations/supabase_schema-v11.sql
psql "$DB_URL" -f backend/migrations/supabase_schema-v12.sql
psql "$DB_URL" -f backend/migrations/supabase_schema-v13.sql      # before the function; fine while Pis are running
psql "$DB_URL" -f backend/migrations/supabase_schema-v15.sql      # without v14 too; without v15 the function still works as before it
supabase secrets set MESH_GATEWAY_TOKEN=<the shared key; leave it as it is while a Pi still uses it>
supabase functions deploy mesh-ingest --no-verify-jwt
```

`--no-verify-jwt` because the gateway authenticates with the `x-gateway-token`
header, not a user login.
If v13 or v15 says it couldn't get a lock, nothing was changed: run it again. Boats need a mesh id + secret in `boats` first:
`firmware/tools/provision_boat.py`.

## Tests

```
cd supabase/functions/mesh-ingest
node --test _test/ingest.test.ts              # Node 22.18+, or: deno test --allow-read _test/
backend/tests/run_local.sh                     # throwaway Postgres, v1..v15, SQL + this integration test
```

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

## Deploy

```
psql "$DB_URL" -f backend/migrations/supabase_schema-v11.sql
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
MESH_PSQL="psql -d <test db with v1..v11>" node --test _test/pg_integration.test.ts
```

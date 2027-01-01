#!/usr/bin/env bash
# Throwaway Postgres with migrations v1..v12, then:
#   1. sql/v12_console.sql                (console functions, village limits, retention)
#   2. v13 on top, sql/v13_gateways.sql   (Pis' keys and numbers, villages), and the same location from two Pis at once
#   3. revert v13 (must leave exactly v12), revert v12, apply both again
#   4. v14 on top of v10 and of v13, sql/v14_village_admins.sql, and its revert
#   5. v15, sql/v15_sos.sql, the same SOS from two Pis at the same moment, and its revert
#   6. v16, sql/v16_cancel.sql, and its revert
#   7. mesh-ingest against the real SQL   (needs node 22.18+; skipped without it)
# Run as a non-root user:  backend/tests/run_local.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
MIG="$HERE/../migrations"
BIN="${PG_BIN:-$(ls -d /usr/lib/postgresql/*/bin 2>/dev/null | sort -V | tail -1)}"
DIR="$(mktemp -d)"; PORT="${PG_PORT:-54329}"
"$BIN/initdb" -D "$DIR/data" -U postgres -A trust >/dev/null
"$BIN/pg_ctl" -D "$DIR/data" -o "-p $PORT -k $DIR -c listen_addresses=''" -l "$DIR/log" start >/dev/null
trap '"$BIN/pg_ctl" -D "$DIR/data" stop -m fast >/dev/null; rm -rf "$DIR"' EXIT
PSQL=(env PGOPTIONS=--client-min-messages=warning psql -h "$DIR" -p "$PORT" -U postgres -v ON_ERROR_STOP=1 -q)

# postgis is created by v4 but never used; drop that line for local runs
apply() { sed -e 's/^create extension if not exists postgis;//' "$2" | "${PSQL[@]}" -d "$1" >/dev/null; }
fresh_db() {
  "${PSQL[@]}" -d postgres -c "create database $1" >/dev/null
  apply "$1" "$HERE/local_bootstrap.sql"
  for v in 1 2 3 4 5 6 7 8 9; do apply "$1" "$MIG/supabase_schema-v$v.sql"; done
  apply "$1" "$MIG/update_roles_temp.sql"; apply "$1" "$MIG/fix_rls_recursion.sql"
  for v in 10 11 12; do apply "$1" "$MIG/supabase_schema-v$v.sql"; done
}

sql() {
  echo "== $2"
  env PGOPTIONS=--client-min-messages=notice psql -h "$DIR" -p "$PORT" -U postgres -v ON_ERROR_STOP=1 -q -o /dev/null -d "$1" -f "$HERE/sql/$2"
}
schema() { "$BIN/pg_dump" -h "$DIR" -p "$PORT" -U postgres -s "$1" | grep -v '^\\\|^--\|^$'; }

fresh_db sb
echo "migrations v1..v12 applied"
sql sb v12_console.sql
apply sb "$MIG/supabase_schema-v13.sql"          # onto a database in use: kept packets get their village, Pis keep their number
[[ "$("${PSQL[@]}" -At -d sb -c "select count(*) filter (where village_id is not null) > 0 and (select bool_and(src_reported is not distinct from mesh_src) from public.mesh_gateways) from public.mesh_frames")" == t ]] || { echo "FAIL: fill-in"; exit 1; }
fresh_db sb13; schema sb13 >"$DIR/v12.sql"
apply sb13 "$MIG/supabase_schema-v13.sql"
sql sb13 v13_gateways.sql

echo "== the same location from two Pis at the same moment"
loc() { "${PSQL[@]}" -At -d sb13 -c "begin; select public.mesh_record_location(115, 99, 8.06, 77.49, 77, 1.5, 214, now(), 0, null, '$1', -8); select pg_sleep($2); commit;" | head -1; }
two="$( (loc harbour-1 0.6 & sleep 0.2; loc kovalam-1 0 & wait) | sort | xargs)"
[[ "$two" == "duplicate ok" ]] || { echo "FAIL: $two"; exit 1; }
echo "stored once"

echo "== reverts"
apply sb13 "$HERE/../migration_reverts/revert_schema-v13.sql"
diff "$DIR/v12.sql" <(schema sb13) || { echo "FAIL: the revert does not leave v12"; exit 1; }
apply sb13 "$HERE/../migration_reverts/revert_schema-v12.sql"
apply sb13 "$MIG/supabase_schema-v12.sql"; apply sb13 "$MIG/supabase_schema-v13.sql"
echo "revert and re-apply ok"

echo "== v14 with and without v11 to v13"
"${PSQL[@]}" -d postgres -c "create database sb10" >/dev/null
apply sb10 "$HERE/local_bootstrap.sql"
for v in 1 2 3 4 5 6 7 8 9; do apply sb10 "$MIG/supabase_schema-v$v.sql"; done
apply sb10 "$MIG/update_roles_temp.sql"; apply sb10 "$MIG/fix_rls_recursion.sql"; apply sb10 "$MIG/supabase_schema-v10.sql"
for db in sb10 sb13; do
  schema $db >"$DIR/before14.sql"
  apply $db "$MIG/supabase_schema-v14.sql"; apply $db "$MIG/supabase_schema-v14.sql"
  sql $db v14_village_admins.sql
  apply $db "$HERE/../migration_reverts/revert_schema-v14.sql"
  diff "$DIR/before14.sql" <(schema $db) || { echo "FAIL: the v14 revert leaves something in $db"; exit 1; }
done
apply sb10 "$MIG/supabase_schema-v14.sql"                     # first v14, then the others
for v in 11 12 13; do apply sb10 "$MIG/supabase_schema-v$v.sql"; done
echo "v14 revert, and v11 to v13 after it, ok"

schema sb13 >"$DIR/before15.sql"
apply sb13 "$MIG/supabase_schema-v15.sql"; apply sb13 "$MIG/supabase_schema-v15.sql"
sql sb13 v15_sos.sql
echo "== the same SOS from two Pis at the same moment"
sos() { echo "select public.mesh_ingest_sos($3, $2, 8.1, 77.4, 60, 1, 0, 0, '$1', now())->>'status';"; }
for gw in harbour-1 kovalam-1; do
  for i in $(seq 300 499); do sos $gw $i 115; done >"$DIR/$gw.sql"
  "${PSQL[@]}" -At -d sb13 -f "$DIR/$gw.sql" >"$DIR/$gw.out" 2>"$DIR/$gw.err" &
done
wait
both="$(paste -d' ' "$DIR/harbour-1.out" "$DIR/kovalam-1.out" | grep -vc '^$')"
cat "$DIR/harbour-1.err" "$DIR/kovalam-1.err" >&2
[[ "$both" == 200 && ! -s "$DIR/harbour-1.err" && ! -s "$DIR/kovalam-1.err" ]] || { echo "FAIL: $both of 200"; exit 1; }
schema sb13 >"$DIR/before16.sql"
apply sb13 "$MIG/supabase_schema-v16.sql"; apply sb13 "$MIG/supabase_schema-v16.sql"
sql sb13 v16_cancel.sql
apply sb13 "$HERE/../migration_reverts/revert_schema-v16.sql"
diff "$DIR/before16.sql" <(schema sb13) || { echo "FAIL: the v16 revert leaves something"; exit 1; }
apply sb13 "$HERE/../migration_reverts/revert_schema-v15.sql"
diff "$DIR/before15.sql" <(schema sb13) || { echo "FAIL: the revert does not leave what was there"; exit 1; }
echo "v15 ok"

if command -v node >/dev/null; then
  echo "== mesh-ingest against Postgres"
  fresh_db sb_ingest
  apply sb_ingest "$MIG/supabase_schema-v13.sql"; apply sb_ingest "$MIG/supabase_schema-v15.sql"
  apply sb_ingest "$HERE/fixtures/mesh_ingest_boats.sql"
  (cd "$ROOT/supabase/functions/mesh-ingest" &&
   MESH_PSQL="psql -h $DIR -p $PORT -U postgres -d sb_ingest" node --test _test/pg_integration.test.ts)
fi
if [[ "${KEEP_SHELL:-}" == 1 ]]; then echo "psql -h $DIR -p $PORT -U postgres sb"; read -r -p "enter to stop "; fi

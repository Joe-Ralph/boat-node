#!/usr/bin/env bash
# Throwaway Postgres with migrations v1..v12, then:
#   1. backend/tests/sql/*.sql            (console functions, village limits, retention)
#   2. revert v12 and apply it again
#   3. mesh-ingest against the real SQL   (needs node 22.18+; skipped without it)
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

fresh_db sb
echo "migrations v1..v12 applied"
for t in "$HERE"/sql/*.sql; do
  echo "== $(basename "$t")"
  env PGOPTIONS=--client-min-messages=notice psql -h "$DIR" -p "$PORT" -U postgres -v ON_ERROR_STOP=1 -q -o /dev/null -d sb -f "$t"
done

echo "== revert v12, apply v12 again"
apply sb "$HERE/../migration_reverts/revert_schema-v12.sql"; apply sb "$MIG/supabase_schema-v12.sql"
echo "revert and re-apply ok"

if command -v node >/dev/null; then
  echo "== mesh-ingest against Postgres"
  fresh_db sb_ingest
  apply sb_ingest "$HERE/fixtures/mesh_ingest_boats.sql"
  (cd "$ROOT/supabase/functions/mesh-ingest" &&
   MESH_PSQL="psql -h $DIR -p $PORT -U postgres -d sb_ingest" node --test _test/pg_integration.test.ts)
fi
if [[ "${KEEP_SHELL:-}" == 1 ]]; then echo "psql -h $DIR -p $PORT -U postgres sb"; read -r -p "enter to stop "; fi

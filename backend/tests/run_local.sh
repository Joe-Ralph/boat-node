#!/usr/bin/env bash
# Spins up a throwaway Postgres, applies v1..v12, runs the SQL tests.
#   backend/tests/run_local.sh            (needs postgres binaries; no postgis needed)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
MIG="$HERE/../migrations"
BIN="${PG_BIN:-$(ls -d /usr/lib/postgresql/*/bin 2>/dev/null | sort -V | tail -1)}"
DIR="$(mktemp -d)"; PORT="${PG_PORT:-54329}"
"$BIN/initdb" -D "$DIR/data" -U postgres -A trust >/dev/null
"$BIN/pg_ctl" -D "$DIR/data" -o "-p $PORT -k $DIR -c listen_addresses=''" -l "$DIR/log" start >/dev/null
trap '"$BIN/pg_ctl" -D "$DIR/data" stop -m fast >/dev/null; rm -rf "$DIR"' EXIT
PSQL=(env PGOPTIONS=--client-min-messages=warning psql -h "$DIR" -p "$PORT" -U postgres -v ON_ERROR_STOP=1 -q)
"${PSQL[@]}" -d postgres -c "create database sb" >/dev/null
# postgis is created by v4 but never used; drop that line for local runs
apply() { sed -e 's/^create extension if not exists postgis;//' "$1" | "${PSQL[@]}" -d sb >/dev/null; }
apply "$HERE/local_bootstrap.sql"
for v in 1 2 3 4 5 6 7 8 9; do apply "$MIG/supabase_schema-v$v.sql"; done
apply "$MIG/update_roles_temp.sql"; apply "$MIG/fix_rls_recursion.sql"
for v in 10 11 12; do apply "$MIG/supabase_schema-v$v.sql"; done
echo "migrations v1..v12 applied"
for t in "$HERE"/sql/*.sql; do
  echo "== $(basename "$t")"
  env PGOPTIONS=--client-min-messages=notice psql -h "$DIR" -p "$PORT" -U postgres -v ON_ERROR_STOP=1 -q -o /dev/null -d sb -f "$t"
done
echo "== revert v12, apply v12 again"
apply "$HERE/../migration_reverts/revert_schema-v12.sql"; apply "$MIG/supabase_schema-v12.sql"
"${PSQL[@]}" -d sb -Atc "select count(*) from public.admin_fleet()" >/dev/null 2>&1 || true
echo "revert and re-apply ok"
if [[ "${KEEP_SHELL:-}" == 1 ]]; then echo "psql -h $DIR -p $PORT -U postgres sb"; read -r -p "enter to stop "; fi

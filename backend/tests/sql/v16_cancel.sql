-- v16: the phone's own SOS, and its cancel beside an SOS from the box. Run by backend/tests/run_local.sh on a throwaway database.
\set ON_ERROR_STOP 1
set client_min_messages = warning;
create or replace function pg_temp.eq(got anyelement, want anyelement, what text) returns void language plpgsql as $$
begin
  if got is distinct from want then raise exception 'FAIL %: got %, want %', what, got, want; end if;
  raise notice 'ok  %', what;
end $$;
insert into auth.users (id, email) values ('b6000000-0000-0000-0000-00000000000a', 'owner@v16'), ('b6000000-0000-0000-0000-00000000000b', 'near@v16');
insert into public.boats (id, name, owner_id) values
  ('c6000000-0000-0000-0000-00000000000a', 'Own', 'b6000000-0000-0000-0000-00000000000a'),
  ('c6000000-0000-0000-0000-00000000000b', 'Near', 'b6000000-0000-0000-0000-00000000000b');
insert into public.boat_live_locations (boat_id, lat, lon, last_updated) values ('c6000000-0000-0000-0000-00000000000b', 12.1, 80.4, now());
insert into public.sos_signals (sender_id, receiver_id, boat_id, lat, long, status, origin, mesh_seq) values
  ('b6000000-0000-0000-0000-00000000000a', 'b6000000-0000-0000-0000-00000000000b', 'c6000000-0000-0000-0000-00000000000a', 12.1, 80.4, 'active', 'mesh', 7);
set client_min_messages = notice;

-- as the app does it: call, count the phones by reading back, cancel
set role authenticated;
set request.jwt.claim.sub = 'b6000000-0000-0000-0000-00000000000a';
select broadcast_sos(p_lat => 12.1001, p_long => 80.4);
select pg_temp.eq((select count(*) from public.sos_signals where sender_id = auth.uid() and origin <> 'mesh'), 1::bigint, 'the caller can read back who it went to');
select pg_temp.eq((select status from public.sos_signals where sender_id = auth.uid() and origin <> 'mesh'), 'pending', 'a phone''s call is pending');
select cancel_sos();
select pg_temp.eq((select count(*) from public.sos_signals where sender_id = auth.uid() and origin <> 'mesh'), 0::bigint, 'the cancel takes it away');
select pg_temp.eq((select string_agg(status, ',') from public.sos_signals where sender_id = auth.uid()), 'active', 'and leaves the call from the box');
select broadcast_sos(p_lat => 20, p_long => 88);
select pg_temp.eq((select count(*) from public.sos_signals where sender_id = auth.uid() and origin <> 'mesh'), 0::bigint, 'nobody near: no call, and no error either');
reset role;
\echo v16 cancel tests passed

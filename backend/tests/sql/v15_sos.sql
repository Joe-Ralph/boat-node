-- v15: an SOS after its cancel, and when it was sent. Run by backend/tests/run_local.sh on a throwaway database.
\set ON_ERROR_STOP 1
set client_min_messages = warning;
create or replace function pg_temp.eq(got anyelement, want anyelement, what text) returns void language plpgsql as $$
begin
  if got is distinct from want then raise exception 'FAIL %: got %, want %', what, got, want; end if;
  raise notice 'ok  %', what;
end $$;
create or replace function pg_temp.call(seq int, sent timestamptz) returns text language sql as
  $$ select public.mesh_ingest_sos(p_src => 115, p_seq => seq, p_lat => 8.1, p_lon => 77.4, p_battery => 60, p_reason => 1,
       p_trigger_short_id => 0, p_hops => 0, p_gateway => 'harbour-1', p_sent_at => sent)->>'status' $$;
create or replace function pg_temp.stands(seq int) returns text language sql as
  $$ select string_agg(distinct status, ',') from public.sos_signals where mesh_seq = seq and origin = 'mesh' $$;
set client_min_messages = notice;

-- the call comes after its cancel
select pg_temp.eq(public.mesh_cancel_sos(115, 200, now() - interval '5 minutes'), 0, 'a cancel for a call that is not here yet');
select pg_temp.eq(pg_temp.call(200, now() - interval '9 minutes'), 'canceled:0', 'the call then comes as canceled');
select pg_temp.eq(pg_temp.stands(200), 'canceled', 'and is kept as canceled');
select pg_temp.eq(pg_temp.call(200, now() - interval '8 minutes'), 'canceled:0', 'its repeat too');

-- a call made after the cancel is a call for help
select public.mesh_cancel_sos(115, 201, now() - interval '5 minutes');
select pg_temp.eq(pg_temp.call(201, now() - interval '1 minute'), 'ok', 'a call from after the cancel counts');
select pg_temp.eq(pg_temp.stands(201), 'active', 'and is active');

-- the usual order
select pg_temp.eq(pg_temp.call(202, now() - interval '40 minutes'), 'ok', 'a late call');
select pg_temp.eq(pg_temp.call(202, now() - interval '39 minutes'), 'duplicate', 'its repeat');
select pg_temp.eq((select round(extract(epoch from now() - min(sent_at)) / 60)::int from public.sos_signals where mesh_seq = 202), 40, 'when it was sent is kept');
select pg_temp.eq(public.mesh_cancel_sos(115, 202, now()) > 0, true, 'then the cancel');
select pg_temp.eq(pg_temp.stands(202), 'canceled', 'ends it');

-- closed by land, then the other Pi's copy, when another boat has come near
insert into auth.users (id, email) values ('b5000000-0000-0000-0000-00000000000b', 'near@v15');
insert into public.boats (id, name, owner_id) values ('c5000000-0000-0000-0000-000000000001', 'Near', 'b5000000-0000-0000-0000-00000000000b');
select pg_temp.eq(pg_temp.call(206, now() - interval '30 minutes'), 'ok', 'a call');
update public.sos_signals set status = 'resolved', ack_status = 2 where mesh_seq = 206;
insert into public.boat_live_locations (boat_id, lat, lon, last_updated) values ('c5000000-0000-0000-0000-000000000001', 8.1, 77.4, now());
select pg_temp.eq(pg_temp.call(206, now() - interval '29 minutes'), 'duplicate', 'its late copy');
select pg_temp.eq(pg_temp.stands(206), 'resolved', 'does not open it again');
select pg_temp.eq(pg_temp.call(207, now()), 'ok', 'the next call');
select pg_temp.eq((select count(*) from public.sos_signals where mesh_seq = 207 and receiver_id = 'b5000000-0000-0000-0000-00000000000b'), 1::bigint, 'reaches that boat');

-- a boat that doesn't know the time
select public.mesh_cancel_sos(115, 208, null);
select pg_temp.eq(pg_temp.call(208, null), 'canceled:0', 'no time: a cancel of the last hour counts');
select public.mesh_cancel_sos(115, 209, null);
update public.mesh_sos_cancels set received_at = now() - interval '2 hours' where mesh_seq = 209;
select pg_temp.eq(pg_temp.call(209, null), 'ok', 'an older one does not');

-- mesh-ingest from before v15
select pg_temp.eq(public.mesh_ingest_sos(p_src => 115, p_seq => 210, p_lat => 8.1, p_lon => 77.4, p_battery => 60, p_reason => 1,
  p_trigger_short_id => 0, p_hops => 0, p_gateway => 'harbour-1')->>'status', 'ok', 'the old mesh-ingest still gets through');
select pg_temp.eq(public.mesh_cancel_sos(p_src => 115, p_cancel_seq => 210) > 0, true, 'and cancels');

insert into auth.users (id, email) values ('b5000000-0000-0000-0000-00000000000a', 'boss@v15');
update public.profiles set role = 'super_admin' where id = 'b5000000-0000-0000-0000-00000000000a';
set role authenticated;
set request.jwt.claim.sub = 'b5000000-0000-0000-0000-00000000000a';
select pg_temp.eq((select round(extract(epoch from created_at - sent_at) / 60)::int from public.admin_sos_feed(50) where mesh_seq = 202), 40, 'the console gets both times');
do $$ begin perform * from public.mesh_sos_cancels; raise exception 'FAIL: readable';
exception when insufficient_privilege then raise notice 'ok  the cancels are for the functions only'; end $$;
reset role;
\echo v15 SOS tests passed

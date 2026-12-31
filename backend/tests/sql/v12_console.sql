-- v12 console tests. Run by backend/tests/run_local.sh on a throwaway database.
\set ON_ERROR_STOP 1
set client_min_messages = warning;

create or replace function pg_temp.eq(got anyelement, want anyelement, what text) returns void language plpgsql as $$
begin
  if got is distinct from want then raise exception 'FAIL %: got %, want %', what, got, want; end if;
  raise notice 'ok  %', what;
end $$;

create or replace function pg_temp.fails(stmt text, pattern text, what text) returns void language plpgsql as $$
begin
  begin
    execute stmt;
  exception when others then
    if sqlerrm ~ pattern then raise notice 'ok  % (%)', what, sqlerrm; return; end if;
    raise exception 'FAIL %: wrong error %', what, sqlerrm;
  end;
  raise exception 'FAIL %: no error', what;
end $$;

set client_min_messages = notice;

-- people and places ---------------------------------------------------------
insert into public.villages (id, name, district) values
  ('a0000000-0000-0000-0000-000000000001', 'Chinnamuttam', 'Kanyakumari'),
  ('a0000000-0000-0000-0000-000000000002', 'Kovalam', 'Kanyakumari');
insert into auth.users (id, email) values
  ('b0000000-0000-0000-0000-00000000000a', 'super@x'), ('b0000000-0000-0000-0000-00000000000b', 'adm1@x'),
  ('b0000000-0000-0000-0000-00000000000c', 'adm2@x'), ('b0000000-0000-0000-0000-00000000000d', 'owner@x'),
  ('b0000000-0000-0000-0000-00000000000e', 'land1@x');
update public.profiles p set display_name = v.dn, role = v.role, village_id = v.vil
  from (values
  ('b0000000-0000-0000-0000-00000000000a'::uuid, 'Joe', 'super_admin', null::uuid),
  ('b0000000-0000-0000-0000-00000000000b', 'K. Xavier', 'land_admin', 'a0000000-0000-0000-0000-000000000001'),
  ('b0000000-0000-0000-0000-00000000000c', 'M. Anthony', 'land_admin', 'a0000000-0000-0000-0000-000000000002'),
  ('b0000000-0000-0000-0000-00000000000d', 'S. Arulraj', 'owner', 'a0000000-0000-0000-0000-000000000001'),
  ('b0000000-0000-0000-0000-00000000000e', 'Land One', 'land_user', 'a0000000-0000-0000-0000-000000000001')
  ) as v(id, dn, role, vil) where p.id = v.id;
select pg_temp.eq((select count(*) from public.profiles), 5::bigint, 'profiles made by the signup trigger');
insert into public.boats (id, name, registration_number, owner_id, village_id) values
  ('c0000000-0000-0000-0000-000000000001', 'Arul Matha', 'IND-TN-15-MM-2307',
   'b0000000-0000-0000-0000-00000000000d', 'a0000000-0000-0000-0000-000000000001'),
  ('c0000000-0000-0000-0000-000000000002', 'Annai Velankanni', 'IND-TN-17-KV-0412',
   null, 'a0000000-0000-0000-0000-000000000002');
select public.mesh_provision_boat('c0000000-0000-0000-0000-000000000001', 115, '000102030405060708090a0b0c0d0e0f');
select public.mesh_provision_boat('c0000000-0000-0000-0000-000000000002', 131, '0f0e0d0c0b0a09080706050403020100');

-- ingest side (service role) ------------------------------------------------
select pg_temp.eq(public.mesh_log_frames('[
  {"gateway_id":"harbour-1","kind":"pos","src":115,"seq":10,"hops":0,"ttl":4,"flags":9,"snr":-8.2,"rssi":-118,"size":30,"raw":"ba03","result":"own_position_private"},
  {"gateway_id":"harbour-1","kind":"pos","src":200,"seq":58,"hops":0,"ttl":4,"flags":13,"snr":-4,"rssi":-109,"size":30,"raw":"ba03","result":"unknown_boat"},
  {"gateway_id":"harbour-2","kind":"pos","src":131,"seq":7,"hops":0,"ttl":4,"flags":13,"snr":-11,"rssi":-121,"size":30,"raw":"ba03","result":"ok"},
  {"gateway_id":"harbour-1","kind":"bad","snr":-12,"rssi":-124,"size":12,"raw":"ffff","result":"bad_frame:bad crc"},
  {"gateway_id":"harbour-1","kind":"nonsense","result":"x"}
]'::jsonb), 4, 'mesh_log_frames stores known kinds only');
select pg_temp.eq((select boat_id from public.mesh_frames where src = 115), 'c0000000-0000-0000-0000-000000000001'::uuid, 'boat resolved from mesh id');
select pg_temp.eq((select count(*) from public.mesh_frames where src = 200 and boat_id is null), 1::bigint, 'unknown board kept with no boat');

select public.mesh_gateway_heartbeat('harbour-1', 65520, 0,
  '{"version":"0.3.0","spool_pending":3,"uplink_failures":1,"config":{"freq_mhz":865.2,"datr":"SF9BW125"},"rx":10}');
select pg_temp.eq((select listener_version from public.mesh_gateways where id = 'harbour-1'), '0.3.0', 'heartbeat stores version');
select pg_temp.eq((select spool_pending from public.mesh_gateways where id = 'harbour-1'), 3, 'heartbeat stores backlog');
select pg_temp.eq((select config->>'datr' from public.mesh_gateways where id = 'harbour-1'), 'SF9BW125', 'heartbeat stores radio config');
select public.mesh_gateway_heartbeat('harbour-1', 65520, 2, null);
select pg_temp.eq((select frames_total from public.mesh_gateways where id = 'harbour-1'), 2::bigint, 'heartbeat without stats counts frames');
select pg_temp.eq((select listener_version from public.mesh_gateways where id = 'harbour-1'), '0.3.0', 'heartbeat without stats keeps stats');

-- an SOS from boat 115, then a location so history exists
select public.mesh_ingest_sos(115, 37, 8.1043, 77.4719, 64, 2, 0, 2, 'harbour-1');
select public.mesh_record_location(115, 11, 8.06, 77.49, 77, 1.5, 214, now(), 0, null, 'harbour-1', -8.2);

-- not callable by users
set role authenticated;
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000b';
select pg_temp.fails($q$select public.mesh_log_frames('[]')$q$, 'permission denied', 'users cannot write the frame log');
select pg_temp.fails($q$insert into public.mesh_frames (kind, result) values ('pos', 'ok')$q$, 'permission denied', 'users cannot insert frames');
reset role;

-- village admin 1 (Chinnamuttam) --------------------------------------------
set role authenticated;
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000b';
select pg_temp.eq((select string_agg(name, ',') from public.admin_fleet()), 'Arul Matha', 'village admin sees own village boats only');
select pg_temp.eq((select last_result from public.admin_fleet()), 'own_position_private', 'fleet shows last result');
select pg_temp.eq((select count(*) from public.mesh_frames), 3::bigint, 'village admin sees own + unregistered frames, not Kovalam''s');
select pg_temp.eq((select string_agg(src::text, ',') from public.admin_unknown_sources(24)), '200', 'unknown board listed');
select pg_temp.eq((select count(*) from public.admin_boat_logs(null, now() - interval '1 day', now() + interval '1 hour')), 1::bigint, 'history visible for own boat');
select pg_temp.fails($q$select public.admin_save_boat('c0000000-0000-0000-0000-000000000002', '{"name":"x"}')$q$, 'not_your_village', 'cannot edit another village''s boat');
select pg_temp.fails($q$select public.admin_provision_boat('c0000000-0000-0000-0000-000000000002', null, '00112233445566778899aabbccddeeff')$q$, 'not_your_village', 'cannot provision another village''s boat');
select pg_temp.fails($q$select public.admin_save_settings('{"mesh_frames_keep_days":"7"}')$q$, 'super_admin_only', 'village admin cannot change settings');
select pg_temp.fails($q$select public.admin_save_gateway('harbour-1', '{"name":"x"}')$q$, 'super_admin_only', 'village admin cannot edit gateways');

-- new boat, forced into own village, then provisioned with the next free id
create temp table if not exists t_new (id uuid);
grant all on t_new to authenticated;
insert into t_new select public.admin_save_boat(null,
  '{"name":"Pearl","registration_number":"IND-TN-15-MM-2399","village_id":"a0000000-0000-0000-0000-000000000002","device_id":"BN-70E4"}');
select pg_temp.eq((select village_id from public.admin_fleet() f where f.id = (select id from t_new)),
  'a0000000-0000-0000-0000-000000000001'::uuid, 'new boat lands in the admin''s own village');
select pg_temp.eq(public.admin_provision_boat((select id from t_new), null, '00112233445566778899aabbccddeeff'), 132, 'next free mesh id');
select pg_temp.eq((select has_secret and provisioned_by_name = 'K. Xavier' from public.admin_fleet() f where f.id = (select id from t_new)), true, 'provisioning recorded');
select pg_temp.fails($q$select public.admin_provision_boat((select id from t_new), 115, '00112233445566778899aabbccddeeff')$q$, 'mesh_src_in_use', 'mesh id clash refused');
select pg_temp.fails($q$select public.admin_provision_boat((select id from t_new), 140, 'xyz')$q$, 'secret_must_be_32_hex', 'bad secret refused');

-- SOS feed and marks
select pg_temp.eq((select count(*) from public.admin_sos_feed(50)), 1::bigint, 'one row per SOS');
select pg_temp.eq((select receivers from public.admin_sos_feed(50)), 2::bigint, 'receivers counted (village land users)');
select pg_temp.eq((select event_key from public.admin_sos_feed(50)), 'm:c0000000-0000-0000-0000-000000000001:37', 'mesh event key');
select pg_temp.eq(public.admin_set_sos_ack('m:c0000000-0000-0000-0000-000000000001:37', 1), 2, 'help sent marked on every receiver row');
select pg_temp.eq((select status || '/' || ack_status || '/' || acked_by_name from public.admin_sos_feed(50)), 'active/1/K. Xavier', 'help sent keeps it active');
select pg_temp.eq(public.admin_set_sos_ack('m:c0000000-0000-0000-0000-000000000001:37', 2), 2, 'resolved marked');
select pg_temp.eq((select status from public.admin_sos_feed(50)), 'resolved', 'resolved shows');
select pg_temp.fails($q$select public.admin_set_sos_ack('m:c0000000-0000-0000-0000-000000000001:37', 9)$q$, 'bad_ack', 'bad mark refused');
reset role;

-- the boat's retry now gets land's newer answer
select pg_temp.eq((public.mesh_ingest_sos(115, 37, 8.1043, 77.4719, 64, 2, 0, 2, 'harbour-1'))->>'ack_status', '2', 'retry carries the resolved status');

-- village admin 2 (Kovalam) --------------------------------------------------
set role authenticated;
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000c';
select pg_temp.eq((select string_agg(name, ',') from public.admin_fleet()), 'Annai Velankanni', 'other village admin sees only Kovalam');
select pg_temp.eq((select count(*) from public.admin_sos_feed(50)), 0::bigint, 'no SOS from another village');
select pg_temp.fails($q$select public.admin_set_sos_ack('m:c0000000-0000-0000-0000-000000000001:37', 3)$q$, 'not_your_village', 'cannot mark another village''s SOS');
reset role;

-- a boat owner is not an admin -------------------------------------------------
set role authenticated;
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000d';
select pg_temp.fails('select * from public.admin_fleet()', 'not_an_admin', 'owner cannot open the console');
select pg_temp.eq((select count(*) from public.mesh_frames), 0::bigint, 'owner sees no frames');
select pg_temp.eq((public.admin_whoami())->>'is_admin', 'false', 'whoami says not admin');
reset role;

-- super admin ------------------------------------------------------------------
set role authenticated;
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000a';
select pg_temp.eq((select count(*) from public.admin_fleet()), 3::bigint, 'super admin sees every boat');
select pg_temp.eq((select count(*) from public.mesh_frames), 4::bigint, 'super admin sees every frame');
select public.admin_save_settings('{"mesh_frames_keep_days":"7","console_sos_sound":"false"}');
select pg_temp.eq((select value from public.app_settings where key = 'mesh_frames_keep_days'), '7', 'retention saved');
select pg_temp.fails($q$select public.admin_save_settings('{"mesh_frames_keep_days":"0"}')$q$, 'bad_value', 'retention range enforced');
select pg_temp.fails($q$select public.admin_save_settings('{"wifi_password":"x"}')$q$, 'unknown_setting', 'unknown setting refused');
select public.admin_save_gateway('harbour-1', '{"name":"Chinnamuttam harbour","lat":8.091,"lon":77.53,"village_id":"a0000000-0000-0000-0000-000000000001"}');
select pg_temp.eq((select name from public.mesh_gateways where id = 'harbour-1'), 'Chinnamuttam harbour', 'gateway saved');
select pg_temp.eq((select spool_pending from public.mesh_gateways where id = 'harbour-1'), 3, 'saving a gateway keeps its stats');
select public.admin_unpair_boat('c0000000-0000-0000-0000-000000000002');
reset role;
select pg_temp.eq(public.mesh_boat_secret(131), null::text, 'unpaired boat has no secret for ingest');

-- retention ----------------------------------------------------------------------
insert into public.mesh_frames (received_at, kind, src, result) values (now() - interval '10 days', 'pos', 115, 'ok');
select pg_temp.eq(public.mesh_prune_frames(), 1, 'frames older than the setting are pruned');
select pg_temp.eq((select count(*) from public.mesh_frames), 4::bigint, 'newer frames kept');

\echo v12 console tests passed

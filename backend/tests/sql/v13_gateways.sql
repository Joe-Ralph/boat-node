-- v13: gateways, keys, villages. Run by backend/tests/run_local.sh on a throwaway database.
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


\set super '\'b0000000-0000-0000-0000-00000000000a\''
\set adm1  '\'b0000000-0000-0000-0000-00000000000b\''
\set adm2  '\'b0000000-0000-0000-0000-00000000000c\''
\set v1 '\'a0000000-0000-0000-0000-000000000001\''
\set v2 '\'a0000000-0000-0000-0000-000000000002\''
create function pg_temp.h(k text) returns text language sql as $$ select encode(sha256(convert_to(k, 'utf8')), 'hex') $$;
grant execute on all functions in schema pg_temp to authenticated;

-- A Pi that runs today: shared key, no village, nothing changes for it -------------------------------------
select pg_temp.eq(public.mesh_gateway_auth(pg_temp.h('shared'), true, 'harbour-1'), '{"ok":true,"auth":"shared","id":"harbour-1","src":null}'::jsonb, 'shared key goes on working');
select public.mesh_gateway_heartbeat('harbour-1', 65520, 1, '{"version":"0.3.0"}');
select pg_temp.eq((select mesh_src || '/' || src_reported || '/' || src_assigned from public.mesh_gateways where id = 'harbour-1'), '65520/65520/false', 'its number is noted');
select pg_temp.eq(public.mesh_gateway_auth(pg_temp.h('nonsense'), false, 'harbour-1'), '{"ok":false,"why":"unknown_key"}'::jsonb, 'any other key is turned away');
select pg_temp.eq((select refused_at from public.mesh_gateways where id = 'harbour-1'), null::timestamptz, 'a stranger cannot raise the warning');

-- A second Pi left on the first one's number: the upload must go through ---------------------------------
select public.mesh_gateway_heartbeat('kovalam-1', 65520, 3, null);
select pg_temp.eq((select coalesce(mesh_src::text, 'none') || '/' || src_reported || '/' || frames_total from public.mesh_gateways where id = 'kovalam-1'), 'none/65520/3', 'number clash noted, upload kept');
select public.mesh_gateway_heartbeat('kovalam-1', 65521, 0, null);
select pg_temp.eq((select mesh_src from public.mesh_gateways where id = 'kovalam-1'), 65521, 'a free number is taken over');
select public.mesh_gateway_heartbeat('kovalam-1', 70000, 0, null);
select pg_temp.eq((select mesh_src || '/' || src_reported from public.mesh_gateways where id = 'kovalam-1'), '65521/70000', 'a wrong number is only reported');
select public.mesh_gateway_heartbeat('kovalam-1', 65521, 0, '{"spool_pending":99999999999}');
select pg_temp.eq((select spool_pending from public.mesh_gateways where id = 'kovalam-1'), null::integer, 'absurd stats do not fail the upload');
select public.mesh_gateway_seen('kovalam-1', 65520, 1);
select pg_temp.eq((select frames_total from public.mesh_gateways where id = 'kovalam-1'), 4::bigint, 'the older call works too');
select public.mesh_gateway_heartbeat('kovalam-1', 65521, 0, null);

-- The console: numbers ------------------------------------------------------------------------------------
set role authenticated;
set request.jwt.claim.sub = :adm1;
select pg_temp.fails($q$select public.admin_add_gateway('x', '{}')$q$, 'super_admin_only', 'village admin cannot add a Pi');
select pg_temp.fails($q$select public.admin_add_gateway_key('harbour-1', repeat('a', 64), 'abcd')$q$, 'super_admin_only', 'village admin cannot make a key');
select pg_temp.fails($q$select public.admin_cancel_gateway_keys('harbour-1')$q$, 'super_admin_only', 'village admin cannot cancel a key');
select pg_temp.fails($q$select * from public.admin_gateway_keys()$q$, 'super_admin_only', 'village admin cannot list keys');
select pg_temp.fails($q$select * from public.mesh_gateway_keys$q$, 'permission denied', 'nobody reads key hashes');
select pg_temp.fails($q$select public.mesh_gateway_auth('x', true, 'harbour-1')$q$, 'permission denied', 'users cannot sign in as a Pi');
set request.jwt.claim.sub = :super;
select pg_temp.fails($q$select * from public.mesh_gateway_keys$q$, 'permission denied', 'nor does a super admin');
select public.admin_save_gateway('harbour-1', jsonb_build_object('name', 'Chinnamuttam harbour', 'village_id', :v1, 'mesh_src', 65520));
select pg_temp.fails($q$select public.admin_add_gateway('harbour-1', '{}')$q$, 'gateway_exists', 'adding does not overwrite');
select pg_temp.fails($q$select public.admin_add_gateway('new-1', '{"mesh_src":65520}')$q$, 'gateway_number_in_use:harbour-1', 'a chosen number is taken');
select pg_temp.fails($q$select public.admin_add_gateway('new-1', '{"mesh_src":65535}')$q$, 'bad_gateway_number', 'number out of range');
select public.admin_add_gateway('new-1', jsonb_build_object('name', 'New', 'village_id', :v2, 'mesh_src', 65521));
reset role;
select pg_temp.eq((select mesh_src from public.mesh_gateways where id = 'kovalam-1'), null::integer, 'a number that was only used goes to the Pi it was chosen for');
select public.mesh_gateway_heartbeat('kovalam-1', 65521, 0, null);
select pg_temp.eq((select mesh_src from public.mesh_gateways where id = 'new-1'), 65521, 'and stays there');
select public.mesh_gateway_heartbeat('harbour-1', 65525, 0, null);
select pg_temp.eq((select mesh_src || '/' || src_reported from public.mesh_gateways where id = 'harbour-1'), '65520/65525', 'chosen and used number side by side');
set role authenticated;
select public.admin_save_gateway('kovalam-1', jsonb_build_object('name', 'Kovalam', 'village_id', :v2));
select public.admin_save_gateway('harbour-1', jsonb_build_object('name', 'Chinnamuttam harbour', 'village_id', :v1));
select pg_temp.eq((select mesh_src || '/' || src_assigned from public.mesh_gateways where id = 'harbour-1'), '65520/true', 'saving without a number keeps it');
select public.admin_save_gateway('harbour-1', jsonb_build_object('name', 'Chinnamuttam harbour', 'village_id', :v1, 'mesh_src', null));
select pg_temp.eq((select mesh_src || '/' || src_assigned from public.mesh_gateways where id = 'harbour-1'), null::text, 'a number can be given back');

-- Keys ----------------------------------------------------------------------------------------------------
select pg_temp.fails($q$select public.admin_add_gateway_key('nope', repeat('a', 64), 'abcd')$q$, 'gateway_not_found', 'key only for a Pi that is there');
select pg_temp.fails($q$select public.admin_add_gateway_key('new-1', 'the key itself', 'abcd')$q$, 'bad_key', 'only a hash is taken');
select public.admin_add_gateway_key('new-1', pg_temp.h('lost'), 'lost') is not null;
select public.admin_add_gateway_key('new-1', pg_temp.h('one'), '-one') is not null;
reset role;
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('lost'), false, 'new-1'))->>'why', 'key_cancelled', 'a key never used is replaced by the next');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('shared'), true, 'new-1'))->>'ok', 'true', 'a Pi may use the shared key until it has its own');
select pg_temp.eq(public.mesh_gateway_auth(pg_temp.h('one'), false, 'new-1'), '{"ok":true,"auth":"own","id":"new-1","src":65521}'::jsonb, 'own key: who it is and its number');
select pg_temp.eq(public.mesh_gateway_auth(pg_temp.h('one'), false, 'harbour-1'), '{"ok":true,"auth":"own","id":"new-1","src":65521}'::jsonb, 'a Pi can only report as itself');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('shared'), true, 'new-1'))->>'why', 'has_own_key', 'the shared key can no longer stand in for it');
select pg_temp.eq((select refused_why || '/' || last_auth from public.mesh_gateways where id = 'new-1'), 'has_own_key/own', 'and the try is noted');
set role authenticated;
select public.admin_add_gateway_key('new-1', pg_temp.h('two'), '-two') is not null;
reset role;
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('one'), false, 'new-1'))->>'ok', 'true', 'the old key works until the new one is used');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('two'), false, 'new-1'))->>'ok', 'true', 'new key used');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('one'), false, 'new-1'))->>'why', 'key_cancelled', 'then the old one is done');
set role authenticated;
select public.admin_add_gateway_key('kovalam-1', pg_temp.h('kov'), '-kov') is not null;
select pg_temp.eq(public.admin_cancel_gateway_keys('new-1'), 1, 'key cancelled');
select pg_temp.eq((select string_agg(hint || ':' || (revoked_at is not null) || ':' || created_by_name, ' ' order by gateway_id, hint) from public.admin_gateway_keys()), '-kov:false:Joe -one:true:Joe -two:true:Joe lost:true:Joe', 'keys listed without the key');
reset role;
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('two'), false, 'new-1'))->>'why', 'key_cancelled', 'a cancelled key is turned away');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('shared'), true, 'new-1'))->>'why', 'has_own_key', 'also with the shared key');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('kov'), false, 'kovalam-1'))->>'ok', 'true', 'the other Pis go on');
set role authenticated;
select public.admin_cancel_gateway_keys('harbour-1');
reset role;
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('shared'), true, 'harbour-1'))->>'ok', 'false', 'a Pi on the shared key can be cancelled too');
update public.mesh_gateways set own_key_only = false where id = 'harbour-1';
set role authenticated;
select public.admin_save_settings('{"mesh_shared_key":"false"}');
reset role;
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('shared'), true, 'harbour-1'))->>'why', 'shared_key_off', 'shared key turned off');
select pg_temp.eq((public.mesh_gateway_auth(pg_temp.h('kov'), false, 'kovalam-1'))->>'ok', 'true', 'own keys do not care');
set role authenticated;
select public.admin_save_settings('{"mesh_shared_key":"true"}');
select pg_temp.fails($q$select public.admin_save_settings('{"mesh_shared_key":"maybe"}')$q$, 'bad_value', 'only on or off');
reset role;

-- Villages ------------------------------------------------------------------------------------------------
insert into public.mesh_gateways (id) values ('no-village');
select pg_temp.eq(public.mesh_log_frames('[
  {"gateway_id":"harbour-1","kind":"pos","src":115,"seq":10,"result":"ok"},
  {"gateway_id":"kovalam-1","kind":"pos","src":115,"seq":10,"result":"duplicate"},
  {"gateway_id":"harbour-1","kind":"pos","src":200,"seq":58,"result":"unknown_boat"},
  {"gateway_id":"kovalam-1","kind":"pos","src":201,"seq":58,"result":"unknown_boat"},
  {"gateway_id":"no-village","kind":"pos","src":202,"seq":1,"result":"unknown_boat"},
  {"gateway_id":"kovalam-1","kind":"pos","src":131,"seq":7,"result":"ok"},
  {"gateway_id":"harbour-1","kind":"pos","src":131,"seq":7,"result":"duplicate"},
  {"gateway_id":"harbour-1","kind":"bad","raw":"ffff","result":"bad_frame:bad crc"}
]'::jsonb), 8, 'frames from three Pis');
select pg_temp.eq((select count(*) from public.mesh_frames where village_id = :v1), 4::bigint, 'village 1: its boat by either Pi, and what only its Pi heard');
select pg_temp.eq((select count(*) from public.mesh_frames where village_id is null), 1::bigint, 'no village: only from the Pi without one');
set role authenticated;
set request.jwt.claim.sub = :adm1;
select pg_temp.eq((select string_agg(id, ',') from public.mesh_gateways), 'harbour-1', 'village admin sees own Pis');
select pg_temp.eq((select string_agg(coalesce(src::text, 'bad') || '@' || gateway_id, ' ' order by id) from public.mesh_frames), '115@harbour-1 115@kovalam-1 200@harbour-1 bad@harbour-1', 'own boats by any Pi, the rest by own Pis');
select pg_temp.eq((select string_agg(src::text, ',') from public.admin_unknown_sources(24)), '200', 'unregistered boards of own Pis only');
set request.jwt.claim.sub = :adm2;
select pg_temp.eq((select string_agg(id, ',' order by id) from public.mesh_gateways), 'kovalam-1,new-1', 'the other village sees its own');
select pg_temp.eq((select string_agg(src::text, ',') from public.admin_unknown_sources(24)), '201', 'and its own boards');
select pg_temp.eq((select count(*) from public.admin_unknown_sources(24, :v1)), 0::bigint, 'asking for another village shows nothing');
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000d';
select pg_temp.eq((select count(*) from public.mesh_gateways), 0::bigint, 'a boat owner sees no Pis');
select pg_temp.eq((select count(*) from public.mesh_frames), 0::bigint, 'and no frames');
set request.jwt.claim.sub = :super;
select pg_temp.eq((select count(*) from public.mesh_gateways), 4::bigint, 'super admin sees every Pi');
select pg_temp.eq((select count(*) from public.admin_unknown_sources(24)), 3::bigint, 'and every board');
select pg_temp.eq((select string_agg(src::text, ',') from public.admin_unknown_sources(24, :v2)), '201', 'or those of one village');

-- A Pi or a boat that moves to another village takes its packets along
select public.admin_save_gateway('no-village', jsonb_build_object('name', 'Placed now', 'village_id', :v2));
select pg_temp.eq(public.admin_move_frames(p_gateway => 'no-village', p_limit => 1), 1, 'its packets follow, some at a time');
select public.admin_move_frames(p_gateway => 'no-village');
select pg_temp.eq(public.admin_move_frames(p_gateway => 'no-village'), 0, 'until none is left');
select pg_temp.eq((select string_agg(src::text, ',' order by src) from public.admin_unknown_sources(24, :v2)), '201,202', 'a board heard before the Pi had a village');
select public.admin_save_boat('c0000000-0000-0000-0000-000000000001', jsonb_build_object('name', 'Arul Matha', 'village_id', :v2));
select pg_temp.eq(public.admin_move_frames(p_boat => 'c0000000-0000-0000-0000-000000000001'), 2, 'a boat''s packets too');
select pg_temp.eq((select count(*) from public.mesh_frames where src = 115 and village_id = :v2), 2::bigint, 'a boat''s packets move with it');
set request.jwt.claim.sub = :adm1;
select pg_temp.eq((select count(*) from public.mesh_frames where src = 115), 0::bigint, 'and its old village no longer sees them');
select pg_temp.fails($q$select public.admin_move_frames(p_boat => 'c0000000-0000-0000-0000-000000000001')$q$, 'not_allowed', 'nor may it move them');
select pg_temp.fails($q$select public.admin_move_frames()$q$, 'not_allowed', 'one boat or one Pi at a time');
set request.jwt.claim.sub = :super;
select public.admin_save_boat('c0000000-0000-0000-0000-000000000001', jsonb_build_object('name', 'Arul Matha', 'village_id', :v1));
select public.admin_move_frames(p_boat => 'c0000000-0000-0000-0000-000000000001');

-- Who may be super admin ----------------------------------------------------------------------------------
set request.jwt.claim.sub = 'b0000000-0000-0000-0000-00000000000d';
select pg_temp.fails($q$update public.profiles set role = 'super_admin' where id = auth.uid()$q$, 'super_admin_only', 'nobody makes themselves super admin');
update public.profiles set role = 'crew', display_name = 'S. A.' where id = auth.uid();
select pg_temp.eq((select role || ' ' || display_name from public.profiles where id = auth.uid()), 'crew S. A.', 'the app''s own profile changes still work');
set request.jwt.claim.sub = :super;
update public.profiles set display_name = 'Joe' where id = auth.uid();
reset role;
reset request.jwt.claim.sub;
update public.profiles set role = 'super_admin' where id = 'b0000000-0000-0000-0000-00000000000e';
select pg_temp.eq((select role from public.profiles where id = 'b0000000-0000-0000-0000-00000000000e'), 'super_admin', 'the SQL editor can still appoint one');
set role authenticated;
set request.jwt.claim.sub = :super;

-- Boats' ids ----------------------------------------------------------------------------------------------
select pg_temp.eq(public.admin_next_mesh_src(), 1, 'lowest free id');
reset role;
insert into public.boats (name, mesh_src_id) select 'b' || s, s from generate_series(1, 231) s
  where s not in (115, 131, 51, 60, 200) and s % 57 < 51;
insert into public.boats (name, mesh_src_id) values ('far', 292), ('far2', 432);              -- 292 % 232 = 60, 432 % 232 = 200
set role authenticated;
select pg_temp.eq(public.admin_next_mesh_src(), 51, 'then the slots other Pis use');
reset role;
insert into public.boats (name, mesh_src_id) select 'c' || s, s from generate_series(1, 231) s
  where not exists (select 1 from public.boats where mesh_src_id = s);
set role authenticated;
select pg_temp.eq(public.admin_next_mesh_src(), 232, 'then above');
reset role;

-- Same location from two Pis ------------------------------------------------------------------------------
select pg_temp.eq(public.mesh_record_location(115, 11, 8.06, 77.49, 77, 1.5, 214, now(), 0, null, 'harbour-1', -8.2), 'ok', 'first Pi');
select pg_temp.eq(public.mesh_record_location(115, 11, 8.06, 77.49, 77, 1.5, 214, now(), 0, null, 'kovalam-1', -9), 'duplicate', 'second Pi');

select pg_temp.eq(public.mesh_record_location(115, 5, 8.06, 77.49, 77, 1.5, 214, now() - interval '3 hours', 0, null, 'harbour-1', -8.2), 'ok', 'a Pi that was offline');
select pg_temp.eq(public.mesh_record_location(115, 5, 8.06, 77.49, 77, 1.5, 214, now() - interval '3 hours' + interval '4 seconds', 1, 104, 'kovalam-1', -9), 'duplicate', 'and another one, with the same location hours old');

\echo v13 gateway tests passed

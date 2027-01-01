-- v14: who appoints village admins. Run by backend/tests/run_local.sh on a throwaway database, with and without v11 to v13.
\set ON_ERROR_STOP 1
set client_min_messages = warning;
create or replace function pg_temp.eq(got anyelement, want anyelement, what text) returns void language plpgsql as $$
begin
  if got is distinct from want then raise exception 'FAIL %: got %, want %', what, got, want; end if;
  raise notice 'ok  %', what;
end $$;
create or replace function pg_temp.fails(stmt text, pattern text, what text) returns void language plpgsql as $$
begin
  begin execute stmt;
  exception when others then
    if sqlerrm ~ pattern then raise notice 'ok  % (%)', what, sqlerrm; return; end if;
    raise exception 'FAIL %: wrong error %', what, sqlerrm;
  end;
  raise exception 'FAIL %: no error', what;
end $$;
set client_min_messages = notice;

\set va '\'a4000000-0000-0000-0000-000000000001\''
\set vb '\'a4000000-0000-0000-0000-000000000002\''
\set super '\'b4000000-0000-0000-0000-00000000000a\''
\set admin '\'b4000000-0000-0000-0000-00000000000b\''
\set owner '\'b4000000-0000-0000-0000-00000000000c\''
insert into public.villages (id, name, district) values (:va, 'Manakudy', 'K'), (:vb, 'Colachel', 'K');
insert into auth.users (id, email) values (:super, 'boss@v14'), (:admin, 'admin@v14'), (:owner, 'Owner@v14');
update public.profiles set role = 'super_admin' where id = :super;
update public.profiles set role = 'land_admin', village_id = :va where id = :admin;
select pg_temp.eq((select count(*) from public.profiles where email like '%@v14' and role in ('super_admin', 'land_admin')), 2::bigint, 'the SQL editor still sets roles');

set role authenticated;
-- an ordinary user ---------------------------------------------------------------------------------------
set request.jwt.claim.sub = :owner;
update public.profiles set role = 'owner', village_id = :va, display_name = 'S. Raj' where id = auth.uid();
select pg_temp.eq((select role from public.profiles where id = auth.uid()), 'owner', 'the app''s profile screen: a boat owner');
update public.profiles set role = 'land_user', village_id = :vb where id = auth.uid();
update public.profiles set role = 'crew' where id = auth.uid();
select pg_temp.eq((select role from public.profiles where id = auth.uid()), 'crew', 'and the other roles');
select pg_temp.fails($q$update public.profiles set role = 'land_admin' where id = auth.uid()$q$, 'super_admin_only', 'but not village admin');
select pg_temp.fails($q$update public.profiles set role = 'land_admin', village_id = 'a4000000-0000-0000-0000-000000000001' where id = auth.uid()$q$, 'super_admin_only', 'nor with a village');
select pg_temp.fails($q$update public.profiles set role = 'super_admin' where id = auth.uid()$q$, 'super_admin_only', 'nor super admin');
select pg_temp.fails($q$insert into public.profiles (id, role) values (auth.uid(), 'land_admin') on conflict (id) do update set role = excluded.role$q$, 'super_admin_only', 'nor by way of an insert');
select pg_temp.fails($q$select * from public.admin_admins()$q$, 'super_admin_only', 'no list of admins');
select pg_temp.fails($q$select public.admin_appoint_village_admin('owner@v14', 'a4000000-0000-0000-0000-000000000001')$q$, 'super_admin_only', 'no appointing');
select pg_temp.fails($q$select public.admin_remove_village_admin('b4000000-0000-0000-0000-00000000000b')$q$, 'super_admin_only', 'no removing');

-- a village admin ----------------------------------------------------------------------------------------
set request.jwt.claim.sub = :admin;
update public.profiles set display_name = 'K. X.' where id = auth.uid();
update public.profiles set role = 'land_admin', village_id = :va where id = auth.uid();
select pg_temp.eq((select display_name from public.profiles where id = auth.uid()), 'K. X.', 'a village admin can change the name');
select pg_temp.fails($q$update public.profiles set village_id = 'a4000000-0000-0000-0000-000000000002' where id = auth.uid()$q$, 'super_admin_only', 'but not the village');
select pg_temp.fails($q$select public.admin_appoint_village_admin('owner@v14', 'a4000000-0000-0000-0000-000000000001')$q$, 'super_admin_only', 'nor appoint another one');

-- a super admin ------------------------------------------------------------------------------------------
set request.jwt.claim.sub = :super;
select pg_temp.eq(public.admin_appoint_village_admin(' owner@V14 ', :vb), :owner::uuid, 'a super admin appoints one');
select pg_temp.eq((select string_agg(email || ':' || role || ':' || coalesce(village_name, '-'), ' ' order by email) from public.admin_admins() where email like '%v14'),
  'Owner@v14:land_admin:Colachel admin@v14:land_admin:Manakudy boss@v14:super_admin:-', 'and sees who there is');
select public.admin_appoint_village_admin('owner@v14', :va);
select pg_temp.eq((select village_id from public.profiles where id = :owner), :va::uuid, 'moves one to another village');
select pg_temp.fails($q$select public.admin_appoint_village_admin('nobody@v14', 'a4000000-0000-0000-0000-000000000001')$q$, 'no_such_person', 'someone who never signed in');
select pg_temp.fails($q$select public.admin_appoint_village_admin('owner@v14', null)$q$, 'pick_a_village', 'no village');
select pg_temp.fails($q$select public.admin_appoint_village_admin('boss@v14', 'a4000000-0000-0000-0000-000000000001')$q$, 'is_super_admin', 'not a super admin by mistake');
select public.admin_remove_village_admin(:owner);
select pg_temp.eq((select role from public.profiles where id = :owner), 'land_user', 'and takes the role back');
select pg_temp.fails($q$select public.admin_remove_village_admin('b4000000-0000-0000-0000-00000000000a')$q$, 'no_such_person', 'that is for village admins only');

-- The address in a profile is the person's own to change. The one they sign in with counts.
set request.jwt.claim.sub = :owner;
update public.profiles set email = 'admin2@v14' where id = auth.uid();
set request.jwt.claim.sub = :super;
select pg_temp.fails($q$select public.admin_appoint_village_admin('admin2@v14', 'a4000000-0000-0000-0000-000000000001')$q$, 'no_such_person', 'the sign-in address counts');
reset request.jwt.claim.sub;
reset role;
set role anon;
select pg_temp.fails($q$select * from public.admin_admins()$q$, 'permission denied', 'nothing for someone not signed in');
reset role;

\echo v14 village admin tests passed

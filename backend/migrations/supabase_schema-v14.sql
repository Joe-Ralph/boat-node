-- Schema v14: village admins are appointed in the console
--
--   * A super admin appoints a village admin (role land_admin) in the console, under Settings, and can take the role back.
--   * A village admin's village is set there too.
--
-- Needs only the tables of v1, so it can go in before or after v11 to v13. Changes nobody's present role.
-- Revert: backend/migration_reverts/revert_schema-v14.sql

begin;
set local lock_timeout = '5s';

create or replace function public.guard_admin_roles()
returns trigger language plpgsql security definer set search_path = public as $$
begin
  -- Without a signed-in user it is the SQL editor or the service key.
  if auth.uid() is null or exists (select 1 from public.profiles where id = auth.uid() and role = 'super_admin') then
    return new;
  end if;
  if new.role in ('land_admin', 'super_admin')
     and (tg_op = 'INSERT' or new.role is distinct from old.role or new.village_id is distinct from old.village_id) then
    raise exception 'super_admin_only: village admins are appointed in the admin console' using errcode = '42501';
  end if;
  return new;
end $$;

drop trigger if exists guard_admin_roles on public.profiles;
create trigger guard_admin_roles
  before insert or update on public.profiles
  for each row execute function public.guard_admin_roles();

create or replace function public.require_super_admin()
returns void language plpgsql stable security definer set search_path = public as $$
begin
  if not exists (select 1 from public.profiles where id = auth.uid() and role = 'super_admin') then
    raise exception 'super_admin_only' using errcode = '42501';
  end if;
end $$;

-- Everyone with an admin role. The address is the one they sign in with.
create or replace function public.admin_admins()
returns table (id uuid, display_name text, email text, role text, village_id uuid, village_name text)
language plpgsql stable security definer set search_path = public as $$
begin
  perform public.require_super_admin();
  return query
    select p.id, p.display_name, u.email::text, p.role, p.village_id, v.name
      from public.profiles p
      join auth.users u on u.id = p.id
      left join public.villages v on v.id = p.village_id
     where p.role in ('land_admin', 'super_admin')
     order by p.role desc, v.name nulls last, u.email;
end $$;

-- Makes the person who signs in with this address the admin of a village, or moves an admin to another one.
create or replace function public.admin_appoint_village_admin(p_email text, p_village uuid)
returns uuid language plpgsql security definer set search_path = public as $$
declare
  v_id   uuid;
  v_role text;
begin
  perform public.require_super_admin();
  if not exists (select 1 from public.villages where id = p_village) then raise exception 'pick_a_village'; end if;
  select p.id, p.role into v_id, v_role
    from auth.users u join public.profiles p on p.id = u.id
   where lower(u.email) = lower(trim(p_email));
  if v_id is null then raise exception 'no_such_person'; end if;
  if v_role = 'super_admin' then raise exception 'is_super_admin'; end if;
  update public.profiles set role = 'land_admin', village_id = p_village, updated_at = now() where id = v_id;
  return v_id;
end $$;

-- Back to an ordinary land user of the same village.
create or replace function public.admin_remove_village_admin(p_user uuid)
returns void language plpgsql security definer set search_path = public as $$
begin
  perform public.require_super_admin();
  update public.profiles set role = 'land_user', updated_at = now() where id = p_user and role = 'land_admin';
  if not found then raise exception 'no_such_person'; end if;
end $$;

revoke all on function public.guard_admin_roles() from public, anon, authenticated;
revoke all on function public.require_super_admin() from public, anon, authenticated;
revoke all on function public.admin_admins() from public, anon;
revoke all on function public.admin_appoint_village_admin(text, uuid) from public, anon;
revoke all on function public.admin_remove_village_admin(uuid) from public, anon;
grant execute on function public.admin_admins() to authenticated, service_role;
grant execute on function public.admin_appoint_village_admin(text, uuid) to authenticated, service_role;
grant execute on function public.admin_remove_village_admin(uuid) to authenticated, service_role;

commit;

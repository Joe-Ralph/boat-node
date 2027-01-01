-- Reverts schema v14. Nobody's role changes.
begin;
drop trigger if exists guard_admin_roles on public.profiles;
drop function if exists public.guard_admin_roles();
drop function if exists public.admin_admins();
drop function if exists public.admin_appoint_village_admin(text, uuid);
drop function if exists public.admin_remove_village_admin(uuid);
drop function if exists public.require_super_admin();
commit;

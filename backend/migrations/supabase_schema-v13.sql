-- v13: a gateway Pi in every village.
--
--   * A key for each Pi (mesh_gateway_keys, only its SHA-256 is kept). The key says which Pi it is, so a Pi can only
--     report as itself, and one Pi's key can be cancelled without touching the others.
--   * The key all Pis share today (MESH_GATEWAY_TOKEN) goes on working until a Pi has used a key of its own, or until
--     the setting mesh_shared_key is turned off. So nothing stops when this is applied.
--   * mesh_gateways: which number (address on the radio) a Pi should use and which one it does use, how it signed in
--     last, and whether it was turned away. Two Pis with one number no longer make the whole upload fail.
--   * mesh_frames.village_id: the boat's village, or for a board nobody registered the village of the Pi that heard it.
--   * Village admins see their own village's Pis, and unregistered boards and broken packets only from those.
--     A Pi with no village set is seen by super admins only.
--   * The same location from two Pis at the same moment is stored once.
--   * The next free mesh id comes from the numbers that fit the radio's 30 s plan.
--
--   * Nobody can make themselves super admin any more. (Until now a signed-in user could, by changing their own
--     profile, and super admins make the keys.)
--
-- Apply this first, then deploy mesh-ingest, then the console. The other way round works too.
-- Revert: backend/migration_reverts/revert_schema-v13.sql

begin;
-- Pis post all the time. Don't make them queue up behind this if something else holds the tables: fail, and try again.
set local lock_timeout = '5s';

-------------------------------------------------------------------------------
-- 1. Gateways: number, keys, sign-in
-------------------------------------------------------------------------------

alter table public.mesh_gateways
  add column if not exists src_assigned  boolean not null default false,   -- mesh_src was chosen in the console
  add column if not exists src_reported  integer,                          -- the number the Pi uses now
  add column if not exists own_key_only  boolean not null default false,   -- the shared key no longer counts for this one
  add column if not exists last_auth     text check (last_auth in ('own', 'shared')),
  add column if not exists refused_at    timestamptz,                      -- last turned away
  add column if not exists refused_why   text;

-- Until a Pi reports again, the number it had is the one it uses.
update public.mesh_gateways set src_reported = mesh_src where src_reported is null;

create table if not exists public.mesh_gateway_keys (
  id             uuid primary key default gen_random_uuid(),
  gateway_id     text not null references public.mesh_gateways(id) on delete cascade on update cascade,
  key_hash       text not null unique check (key_hash ~ '^[0-9a-f]{64}$'),  -- SHA-256 of the key, which is 192 random bits
  hint           text check (length(hint) <= 8),                           -- its last characters, to tell keys apart
  created_at     timestamptz not null default now(),
  created_by     uuid references public.profiles(id) on delete set null,
  first_used_at  timestamptz,
  last_used_at   timestamptz,
  revoked_at     timestamptz
);
create index if not exists mesh_gateway_keys_gateway on public.mesh_gateway_keys (gateway_id);

-- Nobody reads this table directly: the functions below do.
alter table public.mesh_gateway_keys enable row level security;
revoke all on public.mesh_gateway_keys from public, anon, authenticated;
grant all on public.mesh_gateway_keys to service_role;

insert into public.app_settings (key, value, description) values
  ('mesh_shared_key', 'true', 'Pis without a key of their own may use the shared one')
on conflict (key) do nothing;

-- Who is this Pi? p_key_hash: SHA-256 of the key it sent. p_shared: that key is the shared one. p_id: who it says it is.
-- A key of its own decides who it is, whatever it says.
create or replace function public.mesh_gateway_auth(p_key_hash text, p_shared boolean, p_id text)
returns jsonb language plpgsql security definer set search_path = public as $$
declare
  k      public.mesh_gateway_keys%rowtype;
  g      public.mesh_gateways%rowtype;
  v_why  text;
begin
  select * into k from public.mesh_gateway_keys where key_hash = p_key_hash;
  if found then
    if k.revoked_at is not null then
      update public.mesh_gateways set refused_at = now(), refused_why = 'key_cancelled' where id = k.gateway_id;
      return jsonb_build_object('ok', false, 'why', 'key_cancelled');
    end if;
    if k.first_used_at is null then
      -- The Pi has its new key now: older ones are done with.
      update public.mesh_gateway_keys set revoked_at = now()
       where gateway_id = k.gateway_id and id <> k.id and revoked_at is null and created_at <= k.created_at;
    end if;
    if k.last_used_at is null or k.last_used_at < now() - interval '1 minute' then
      update public.mesh_gateway_keys set first_used_at = coalesce(first_used_at, now()), last_used_at = now() where id = k.id;
    end if;
    update public.mesh_gateways set own_key_only = true, last_auth = 'own'
     where id = k.gateway_id and (not own_key_only or last_auth is distinct from 'own');
    select * into g from public.mesh_gateways where id = k.gateway_id;
    return jsonb_build_object('ok', true, 'auth', 'own', 'id', g.id, 'src', case when g.src_assigned then g.mesh_src end);
  end if;

  if not coalesce(p_shared, false) then
    return jsonb_build_object('ok', false, 'why', 'unknown_key');
  end if;
  select * into g from public.mesh_gateways where id = p_id;
  v_why := case
    when g.own_key_only then 'has_own_key'
    when exists (select 1 from public.app_settings where key = 'mesh_shared_key' and replace(value, '"', '') = 'false') then 'shared_key_off'
  end;
  if v_why is not null then
    update public.mesh_gateways set refused_at = now(), refused_why = v_why where id = p_id;
    return jsonb_build_object('ok', false, 'why', v_why);
  end if;
  update public.mesh_gateways set last_auth = 'shared' where id = p_id and last_auth is distinct from 'shared';
  return jsonb_build_object('ok', true, 'auth', 'shared', 'id', p_id, 'src', null);
end $$;

-- As in v12, but a number that another Pi already has never stops an upload: SOS answers come back in the same reply.
create or replace function public.mesh_gateway_heartbeat(p_id text, p_src integer, p_frames integer, p_stats jsonb)
returns void language plpgsql security definer set search_path = public as $$
begin
  insert into public.mesh_gateways (id, src_reported, last_seen, frames_total)
  values (p_id, p_src, now(), greatest(coalesce(p_frames, 0), 0))
  on conflict (id) do update
     set last_seen = now(),
         src_reported = excluded.src_reported,
         frames_total = public.mesh_gateways.frames_total + greatest(coalesce(p_frames, 0), 0);
  -- A Pi whose number was not chosen in the console keeps the one it uses, if that is free.
  begin
    update public.mesh_gateways g set mesh_src = p_src
     where g.id = p_id and not g.src_assigned and g.mesh_src is distinct from p_src
       and not exists (select 1 from public.mesh_gateways o where o.mesh_src = p_src and o.id <> p_id);
    if not found then
      update public.mesh_gateways g set mesh_src = null
       where g.id = p_id and not g.src_assigned and g.mesh_src is distinct from p_src;
    end if;
  exception when unique_violation or check_violation then null;
  end;
  if p_stats is not null and jsonb_typeof(p_stats) = 'object' then
    update public.mesh_gateways
       set stats = p_stats,
           stats_at = now(),
           listener_version = left(p_stats->>'version', 40),
           config = case when jsonb_typeof(p_stats->'config') = 'object' then p_stats->'config' else config end,
           spool_pending = case when (p_stats->>'spool_pending') ~ '^\d{1,9}$' then (p_stats->>'spool_pending')::int end,
           uplink_failures = case when (p_stats->>'uplink_failures') ~ '^\d{1,9}$' then (p_stats->>'uplink_failures')::int end,
           last_error = left(p_stats->>'last_error', 300)
     where id = p_id;
  end if;
end $$;

create or replace function public.mesh_gateway_seen(p_id text, p_src integer, p_frames integer)
returns void language sql security definer set search_path = public as $$
  select public.mesh_gateway_heartbeat(p_id, p_src, p_frames, null);
$$;

-------------------------------------------------------------------------------
-- 2. Which village a packet belongs to, and who may see it
-------------------------------------------------------------------------------

alter table public.mesh_frames add column if not exists village_id uuid references public.villages(id) on delete set null;
create index if not exists mesh_frames_village_time on public.mesh_frames (village_id, received_at desc);

create or replace function public.mesh_frames_resolve_boat()
returns trigger language plpgsql security definer set search_path = public as $$
begin
  if new.boat_id is null and new.src is not null then
    select id into new.boat_id from public.boats where mesh_src_id = new.src;
  end if;
  if new.boat_id is not null then
    select village_id into new.village_id from public.boats where id = new.boat_id;
  else
    select village_id into new.village_id from public.mesh_gateways where id = new.gateway_id;
  end if;
  return new;
end $$;

-- A boat or a Pi that got another village takes its kept packets along, so that the picker shows what the admins there see.
-- The console calls this after saving, until nothing is left: some thousand at a time, so that no Pi and no SOS waits for it.
create or replace function public.admin_move_frames(p_boat uuid default null, p_gateway text default null, p_limit integer default 2000)
returns integer language plpgsql security definer set search_path = public as $$
declare
  v_village uuid;
  v_n       integer;
begin
  perform public.console_require();
  if (p_boat is null) = (p_gateway is null) or not (case when p_boat is null then public.console_can_gateway(p_gateway) else public.console_can_boat(p_boat) end) then
    raise exception 'not_allowed' using errcode = '42501';
  end if;
  if p_boat is not null then select village_id into v_village from public.boats where id = p_boat;
  else select village_id into v_village from public.mesh_gateways where id = p_gateway; end if;
  with batch as (
    select id from public.mesh_frames
     where (p_boat is not null and boat_id = p_boat or p_gateway is not null and boat_id is null and gateway_id = p_gateway)
       and village_id is distinct from v_village
     order by id limit least(greatest(p_limit, 1), 5000) for update skip locked)
  update public.mesh_frames f set village_id = v_village from batch where f.id = batch.id;
  get diagnostics v_n = row_count;
  return v_n;
end $$;

-- May the caller see this Pi and what only it heard?
create or replace function public.console_can_gateway(p_gateway text)
returns boolean language plpgsql stable security definer set search_path = public as $$
declare r text := public.console_role();
begin
  if r = 'super_admin' then return true; end if;
  if r is distinct from 'land_admin' then return false; end if;
  return exists (select 1 from public.mesh_gateways g
                  where g.id = p_gateway and g.village_id = public.console_village());
end $$;

create or replace function public.console_can_boat(p_boat uuid)
returns boolean language plpgsql stable security definer set search_path = public as $$
declare r text := public.console_role();
begin
  if r = 'super_admin' then return true; end if;
  if r is distinct from 'land_admin' or p_boat is null then return false; end if;
  return exists (select 1 from public.boats b
                  where b.id = p_boat and b.village_id = public.console_village());
end $$;

drop policy if exists "Frames readable by console admins" on public.mesh_frames;
create policy "Frames readable by console admins"
  on public.mesh_frames for select
  using ((select public.console_role()) = 'super_admin'
         or ((select public.console_role()) = 'land_admin' and village_id = (select public.console_village())));

drop policy if exists "Gateways readable by land admins" on public.mesh_gateways;
create policy "Gateways readable by land admins"
  on public.mesh_gateways for select
  using (public.console_can_gateway(id));

drop function if exists public.admin_unknown_sources(integer);
create or replace function public.admin_unknown_sources(p_hours integer default 24, p_village uuid default null)
returns table (src integer, frames bigint, first_at timestamptz, last_at timestamptz,
               last_gateway text, last_snr real, last_rssi real, last_flags smallint, last_result text)
language plpgsql stable security definer set search_path = public as $$
declare
  v_all   boolean := public.console_require() = 'super_admin';
  v_mine  uuid := public.console_village();
begin
  return query
  select f.src, count(*), min(f.received_at), max(f.received_at),
         (array_agg(f.gateway_id order by f.received_at desc))[1],
         (array_agg(f.snr order by f.received_at desc))[1],
         (array_agg(f.rssi order by f.received_at desc))[1],
         (array_agg(f.flags order by f.received_at desc))[1],
         (array_agg(f.result order by f.received_at desc))[1]
    from public.mesh_frames f
   where f.boat_id is null and f.src is not null and f.src between 1 and 65519
     and f.received_at > now() - make_interval(hours => greatest(1, least(coalesce(p_hours, 24), 720)))
     and not exists (select 1 from public.boats b where b.mesh_src_id = f.src)
     and (v_all or f.village_id = v_mine)
     and (p_village is null or f.village_id = p_village)
   group by f.src
   order by max(f.received_at) desc;
end $$;

-------------------------------------------------------------------------------
-- 3. Console: gateways, numbers and keys (super admins)
-------------------------------------------------------------------------------

-- p: {name, lat, lon, village_id, notes, mesh_src}. mesh_src: the number the Pi should use, null for none chosen; leave
-- it out to keep what is there.
create or replace function public.admin_save_gateway(p_id text, p jsonb)
returns void language plpgsql security definer set search_path = public as $$
declare
  v_src   integer := nullif(p->>'mesh_src', '')::integer;
  v_other text;
begin
  perform public.console_require(true);
  if p_id is null or p_id !~ '^[A-Za-z0-9_.-]{1,64}$' then raise exception 'bad_gateway_id'; end if;
  if v_src is not null then
    if v_src not between 65520 and 65534 then raise exception 'bad_gateway_number'; end if;
    -- Chosen for another Pi: no. Only used by one: that one gets another number, and shows a warning until it does.
    select id into v_other from public.mesh_gateways where mesh_src = v_src and id <> p_id and src_assigned;
    if v_other is not null then raise exception 'gateway_number_in_use:%', v_other; end if;
    update public.mesh_gateways set mesh_src = null where mesh_src = v_src and id <> p_id;
  end if;
  insert into public.mesh_gateways (id, name, lat, lon, village_id, notes, mesh_src, src_assigned)
  values (p_id, nullif(p->>'name', ''), (p->>'lat')::double precision, (p->>'lon')::double precision,
          nullif(p->>'village_id', '')::uuid, nullif(p->>'notes', ''), v_src, v_src is not null)
  on conflict (id) do update
     set name = excluded.name, lat = excluded.lat, lon = excluded.lon,
         village_id = excluded.village_id, notes = excluded.notes,
         mesh_src = case when p ? 'mesh_src' then excluded.mesh_src else public.mesh_gateways.mesh_src end,
         src_assigned = case when p ? 'mesh_src' then excluded.src_assigned else public.mesh_gateways.src_assigned end;
end $$;

-- Adding a Pi must not quietly take over one that is there.
create or replace function public.admin_add_gateway(p_id text, p jsonb)
returns void language plpgsql security definer set search_path = public as $$
begin
  perform public.console_require(true);
  if exists (select 1 from public.mesh_gateways where id = p_id) then raise exception 'gateway_exists'; end if;
  perform public.admin_save_gateway(p_id, p);
end $$;

create or replace function public.admin_gateway_keys()
returns table (id uuid, gateway_id text, hint text, created_at timestamptz, created_by_name text,
               first_used_at timestamptz, last_used_at timestamptz, revoked_at timestamptz)
language plpgsql stable security definer set search_path = public as $$
begin
  perform public.console_require(true);
  return query
  select k.id, k.gateway_id, k.hint, k.created_at, coalesce(p.display_name, p.email),
         k.first_used_at, k.last_used_at, k.revoked_at
    from public.mesh_gateway_keys k left join public.profiles p on p.id = k.created_by
   order by k.created_at desc;
end $$;

-- The browser makes the key and shows it once. Only its SHA-256 comes here. Keys the Pi has now go on working until it
-- uses this one.
create or replace function public.admin_add_gateway_key(p_id text, p_key_hash text, p_hint text)
returns uuid language plpgsql security definer set search_path = public as $$
declare v uuid;
begin
  perform public.console_require(true);
  if not exists (select 1 from public.mesh_gateways where id = p_id) then raise exception 'gateway_not_found'; end if;
  if p_key_hash is null or p_key_hash !~ '^[0-9a-f]{64}$' then raise exception 'bad_key'; end if;
  -- A key nobody has used yet was lost or mistyped: the new one replaces it.
  update public.mesh_gateway_keys set revoked_at = now()
   where gateway_id = p_id and first_used_at is null and revoked_at is null;
  insert into public.mesh_gateway_keys (gateway_id, key_hash, hint, created_by)
  values (p_id, p_key_hash, right(p_hint, 4), auth.uid()) returning id into v;
  return v;
end $$;

-- From now on this Pi is turned away, whatever key it has. Returns how many keys that ended.
create or replace function public.admin_cancel_gateway_keys(p_id text)
returns integer language plpgsql security definer set search_path = public as $$
declare v_n integer;
begin
  perform public.console_require(true);
  update public.mesh_gateways set own_key_only = true where id = p_id;
  if not found then raise exception 'gateway_not_found'; end if;
  update public.mesh_gateway_keys set revoked_at = now() where gateway_id = p_id and revoked_at is null;
  get diagnostics v_n = row_count;
  return v_n;
end $$;

create or replace function public.mesh_record_location(
  p_src        integer,
  p_seq        integer,
  p_lat        double precision,
  p_lon        double precision,
  p_battery    integer,
  p_speed      double precision,
  p_heading    double precision,
  p_ts_device  timestamptz,
  p_hops       integer,
  p_via_src    integer,
  p_gateway    text,
  p_snr        real
) returns text
language plpgsql
security definer
set search_path = public
as $$
declare
  v_boat   uuid;
  v_when   timestamptz;
begin
  select id into v_boat from public.boats where mesh_src_id = p_src;
  if v_boat is null then
    return 'unknown_boat';
  end if;
  if p_lat is null or p_lon is null or (p_lat = 0 and p_lon = 0)
     or p_lat not between -90 and 90 or p_lon not between -180 and 180 then
    return 'no_position';
  end if;

  -- Trust the boat's clock only if it is close to ours.
  v_when := case
              when p_ts_device is not null
               and p_ts_device between now() - interval '1 day' and now() + interval '5 minutes'
              then p_ts_device
              else now()
            end;

  -- The same location can reach land twice: heard directly and carried, or by two Pis, whose posts can run at the same
  -- moment. One at a time for each boat, or neither would see the other's row.
  perform pg_advisory_xact_lock(hashtextextended('mesh_location:' || v_boat::text, 0));
  if exists (select 1 from public.boat_logs
              where boat_id = v_boat and source = 'mesh' and mesh_seq = p_seq
                and recorded_at > v_when - interval '1 hour') then
    return 'duplicate';
  end if;

  insert into public.boat_logs (boat_id, lat, lon, battery_level, speed, heading,
                                recorded_at, source, mesh_seq, mesh_hops,
                                via_mesh_src, gateway_id, rx_snr, ts_device)
  values (v_boat, p_lat, p_lon, p_battery, p_speed, p_heading,
          v_when, 'mesh', p_seq, p_hops, p_via_src, p_gateway, p_snr, p_ts_device);

  insert into public.boat_live_locations (boat_id, lat, lon, heading, speed, battery_level, last_updated)
  values (v_boat, p_lat, p_lon, p_heading, p_speed, p_battery, v_when)
  on conflict (boat_id) do update
     set lat = excluded.lat, lon = excluded.lon, heading = excluded.heading,
         speed = excluded.speed, battery_level = excluded.battery_level,
         last_updated = excluded.last_updated
   where public.boat_live_locations.last_updated <= excluded.last_updated;

  return 'ok';
end $$;

create or replace function public.admin_save_settings(p jsonb)
returns void language plpgsql security definer set search_path = public as $$
declare
  k text; v text;
  lim jsonb := '{"mesh_frames_keep_days":[1,90],"console_online_minutes":[1,120],
                 "console_offline_minutes":[2,1440],"console_gateway_down_minutes":[1,60],
                 "sos_broadcast_count":[1,50],"sos_search_radius_meters":[100,100000]}';
begin
  perform public.console_require(true);
  for k, v in select * from jsonb_each_text(p) loop
    if k in ('console_sos_sound', 'mesh_shared_key') then
      if v not in ('true', 'false') then raise exception 'bad_value:%', k; end if;
    elsif lim ? k then
      if v !~ '^\d+$' or v::int < (lim->k->>0)::int or v::int > (lim->k->>1)::int then
        raise exception 'bad_value:%', k;
      end if;
    else
      raise exception 'unknown_setting:%', k;
    end if;
    update public.app_settings set value = v where key = k;
  end loop;
end $$;

-- Boats' ids. Land's "I have these" map has 232 places, and the last six slots of each 30 s are where other Pis send
-- (firmware mesh/slots.h). So: first a free id below 232 clear of those slots, then any free one below 232, then above.
create or replace function public.admin_next_mesh_src()
returns integer language plpgsql stable security definer set search_path = public as $$
declare v int;
begin
  perform public.console_require();
  with used as (select mesh_src_id as src, mesh_src_id % 232 as place from public.boats where mesh_src_id is not null)
  select s into v from generate_series(1, 231) s
   where not exists (select 1 from used where place = s)
   order by s % 57 >= 51, s limit 1;
  if v is null then
    select s into v from generate_series(232, 65519) s
     where s % 57 < 51 and not exists (select 1 from public.boats where mesh_src_id = s) limit 1;
  end if;
  return v;
end $$;

-------------------------------------------------------------------------------
-- 4. Who may be super admin
-------------------------------------------------------------------------------

-- "Users can update own profile" (v1) lets everyone change every column of their own row, the role included. The app needs
-- that for a boat owner's or a village's role, but super admin was never one to pick for oneself.
create or replace function public.guard_super_admin()
returns trigger language plpgsql security definer set search_path = public as $$
begin
  if new.role = 'super_admin' and auth.uid() is not null
     and (tg_op = 'INSERT' or old.role is distinct from new.role)
     and not exists (select 1 from public.profiles where id = auth.uid() and role = 'super_admin') then
    raise exception 'super_admin_only' using errcode = '42501';
  end if;
  return new;
end $$;

drop trigger if exists guard_super_admin on public.profiles;
create trigger guard_super_admin
  before insert or update on public.profiles
  for each row execute function public.guard_super_admin();

-------------------------------------------------------------------------------
-- 5. Grants
-------------------------------------------------------------------------------

do $$
declare f text;
begin
  execute 'revoke all on function public.mesh_gateway_auth(text,boolean,text) from public, anon, authenticated';
  execute 'grant execute on function public.mesh_gateway_auth(text,boolean,text) to service_role';
  execute 'revoke all on function public.guard_super_admin() from public, anon, authenticated';
  foreach f in array array[
    'admin_move_frames(uuid,text,integer)', 'console_can_gateway(text)', 'admin_unknown_sources(integer,uuid)', 'admin_add_gateway(text,jsonb)',
    'admin_gateway_keys()', 'admin_add_gateway_key(text,text,text)', 'admin_cancel_gateway_keys(text)'
  ] loop
    execute format('revoke all on function public.%s from public, anon', f);
    execute format('grant execute on function public.%s to authenticated, service_role', f);
  end loop;
end $$;

commit;

-- Packets kept from before, outside the transaction above: Pis go on posting meanwhile.
update public.mesh_frames f
   set village_id = coalesce((select b.village_id from public.boats b where b.id = f.boat_id),
                             case when f.boat_id is null then (select g.village_id from public.mesh_gateways g where g.id = f.gateway_id) end)
 where f.village_id is null;

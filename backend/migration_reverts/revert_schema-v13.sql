-- Reverts supabase_schema-v13.sql. Every Pi needs the shared key again: do this only while MESH_GATEWAY_TOKEN is still
-- set and the Pis have it.
begin;

drop trigger if exists guard_super_admin on public.profiles;
drop function if exists public.guard_super_admin();
drop trigger if exists mesh_frames_follow_boat on public.boats;
drop trigger if exists mesh_frames_follow_gateway on public.mesh_gateways;
drop function if exists public.mesh_frames_follow_village();
drop policy if exists "Frames readable by console admins" on public.mesh_frames;
drop policy if exists "Gateways readable by land admins" on public.mesh_gateways;
drop function if exists public.admin_cancel_gateway_keys(text);
drop function if exists public.admin_add_gateway_key(text, text, text);
drop function if exists public.admin_gateway_keys();
drop function if exists public.admin_add_gateway(text, jsonb);
drop function if exists public.admin_unknown_sources(integer, uuid);
drop function if exists public.mesh_gateway_auth(text, boolean, text);
drop function if exists public.console_can_gateway(text);
drop table if exists public.mesh_gateway_keys;
delete from public.app_settings where key = 'mesh_shared_key';

create policy "Frames readable by console admins"
  on public.mesh_frames for select
  using (public.console_can_boat(boat_id));
create policy "Gateways readable by land admins"
  on public.mesh_gateways for select
  using (exists (select 1 from public.profiles p
                  where p.id = auth.uid()
                    and p.role in ('land_admin', 'super_admin')));

create or replace function public.mesh_frames_resolve_boat()
returns trigger language plpgsql security definer set search_path = public as $$
begin
  if new.boat_id is null and new.src is not null then
    select id into new.boat_id from public.boats where mesh_src_id = new.src;
  end if;
  return new;
end $$;

create or replace function public.console_can_boat(p_boat uuid)
returns boolean language plpgsql stable security definer set search_path = public as $$
declare r text := public.console_role();
begin
  if r = 'super_admin' then return true; end if;
  if r is distinct from 'land_admin' then return false; end if;
  if p_boat is null then return true; end if;
  return exists (select 1 from public.boats b
                  where b.id = p_boat and b.village_id = public.console_village());
end $$;

create or replace function public.mesh_gateway_heartbeat(p_id text, p_src integer, p_frames integer, p_stats jsonb)
returns void language plpgsql security definer set search_path = public as $$
begin
  insert into public.mesh_gateways (id, mesh_src, last_seen, frames_total)
  values (p_id, p_src, now(), greatest(coalesce(p_frames, 0), 0))
  on conflict (id) do update
     set last_seen = now(),
         mesh_src = excluded.mesh_src,
         frames_total = public.mesh_gateways.frames_total + greatest(coalesce(p_frames, 0), 0);
  if p_stats is not null and jsonb_typeof(p_stats) = 'object' then
    update public.mesh_gateways
       set stats = p_stats,
           stats_at = now(),
           listener_version = left(p_stats->>'version', 40),
           config = case when jsonb_typeof(p_stats->'config') = 'object' then p_stats->'config' else config end,
           spool_pending = case when (p_stats->>'spool_pending') ~ '^\d+$' then (p_stats->>'spool_pending')::int end,
           uplink_failures = case when (p_stats->>'uplink_failures') ~ '^\d+$' then (p_stats->>'uplink_failures')::int end,
           last_error = left(p_stats->>'last_error', 300)
     where id = p_id;
  end if;
end $$;

create or replace function public.admin_unknown_sources(p_hours integer default 24)
returns table (src integer, frames bigint, first_at timestamptz, last_at timestamptz,
               last_gateway text, last_snr real, last_rssi real, last_flags smallint, last_result text)
language plpgsql stable security definer set search_path = public as $$
begin
  perform public.console_require();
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
   group by f.src
   order by max(f.received_at) desc;
end $$;

create or replace function public.admin_save_gateway(p_id text, p jsonb)
returns void language plpgsql security definer set search_path = public as $$
begin
  perform public.console_require(true);
  if p_id is null or p_id !~ '^[A-Za-z0-9_.-]{1,64}$' then raise exception 'bad_gateway_id'; end if;
  insert into public.mesh_gateways (id, name, lat, lon, village_id, notes)
  values (p_id, nullif(p->>'name', ''), (p->>'lat')::double precision, (p->>'lon')::double precision,
          nullif(p->>'village_id', '')::uuid, nullif(p->>'notes', ''))
  on conflict (id) do update
     set name = excluded.name, lat = excluded.lat, lon = excluded.lon,
         village_id = excluded.village_id, notes = excluded.notes;
end $$;

create or replace function public.admin_next_mesh_src()
returns integer language plpgsql stable security definer set search_path = public as $$
declare v int;
begin
  perform public.console_require();
  select coalesce(max(mesh_src_id), 100) + 1 into v from public.boats where mesh_src_id <= 65519;
  if v > 65519 then
    select s into v from generate_series(101, 65519) s
     where not exists (select 1 from public.boats where mesh_src_id = s) limit 1;
  end if;
  return v;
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
    if k = 'console_sos_sound' then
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

  -- The same location can reach land twice (heard directly and carried).
  if exists (select 1 from public.boat_logs
              where boat_id = v_boat and source = 'mesh' and mesh_seq = p_seq
                and recorded_at > now() - interval '1 hour') then
    return 'duplicate';
  end if;

  -- Trust the boat's clock only if it is close to ours.
  v_when := case
              when p_ts_device is not null
               and p_ts_device between now() - interval '1 day' and now() + interval '5 minutes'
              then p_ts_device
              else now()
            end;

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

create or replace function public.mesh_gateway_seen(p_id text, p_src integer, p_frames integer)
returns void
language sql
security definer
set search_path = public
as $$
  insert into public.mesh_gateways (id, mesh_src, last_seen, frames_total)
  values (p_id, p_src, now(), greatest(p_frames, 0))
  on conflict (id) do update
     set last_seen = now(),
         mesh_src = excluded.mesh_src,
         frames_total = public.mesh_gateways.frames_total + greatest(p_frames, 0);
$$;

revoke all on function public.admin_unknown_sources(integer) from public, anon;
grant execute on function public.admin_unknown_sources(integer) to authenticated, service_role;

drop index if exists public.mesh_frames_village_time;
alter table public.mesh_frames drop column if exists village_id;
alter table public.mesh_gateways
  drop column if exists src_assigned, drop column if exists src_reported, drop column if exists own_key_only,
  drop column if exists last_auth, drop column if exists refused_at, drop column if exists refused_why;

commit;

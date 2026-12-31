-- v12: admin console (replaces the ChirpStack console).
--
--   * mesh_frames: every frame land received, with what land did with it
--     (written by mesh-ingest, including frames it rejected or could not decode).
--   * mesh_gateways: location, notes and the listener's own stats (heartbeat).
--   * boats: board serial, hardware revision, firmware, notes, who provisioned it.
--   * sos_signals: who marked land's answer.
--   * Console functions for land admins (their village) and super admins (all):
--     fleet list, save boat, provision / unpair, boards heard but not registered,
--     save gateway, SOS feed + marks, boat history, settings.
--   * Frame log retention: app_settings.mesh_frames_keep_days (14 to start).
--
-- Revert: backend/migration_reverts/revert_schema-v12.sql

begin;

-------------------------------------------------------------------------------
-- 1. Columns
-------------------------------------------------------------------------------

alter table public.boats
  add column if not exists board_serial      text,
  add column if not exists hw_revision       text,
  add column if not exists firmware_version  text,
  add column if not exists notes             text,
  add column if not exists provisioned_at    timestamptz,
  add column if not exists provisioned_by    uuid references public.profiles(id) on delete set null;

alter table public.mesh_gateways
  add column if not exists lat               double precision,
  add column if not exists lon               double precision,
  add column if not exists village_id        uuid references public.villages(id) on delete set null,
  add column if not exists notes             text,
  add column if not exists listener_version  text,
  add column if not exists config            jsonb,
  add column if not exists stats             jsonb,
  add column if not exists stats_at          timestamptz,
  add column if not exists spool_pending     integer,
  add column if not exists uplink_failures   integer,
  add column if not exists last_error        text,
  add column if not exists created_at        timestamptz not null default now();

alter table public.sos_signals
  add column if not exists acked_by          uuid references public.profiles(id) on delete set null;

insert into public.app_settings (key, value, description) values
  ('mesh_frames_keep_days',        '14',   'Days the console keeps raw mesh frames'),
  ('console_online_minutes',       '5',    'A boat heard within this many minutes is online'),
  ('console_offline_minutes',      '30',   'A boat not heard for this many minutes is offline'),
  ('console_gateway_down_minutes', '2',    'A gateway not heard for this many minutes is down'),
  ('console_sos_sound',            'true', 'Console plays an alarm for a new SOS')
on conflict (key) do nothing;

-------------------------------------------------------------------------------
-- 2. mesh_frames
-------------------------------------------------------------------------------

create table if not exists public.mesh_frames (
  id           bigint generated always as identity primary key,
  received_at  timestamptz not null default now(),
  rx_at        timestamptz,                       -- when the gateway heard it
  gateway_id   text,
  kind         text not null
    check (kind in ('pos', 'sos', 'ack', 'cancel', 'relay', 'beacon', 'carried', 'bad')),
  src          integer,
  seq          integer,
  hops         smallint,
  ttl          smallint,
  flags        smallint,
  ts_device    timestamptz,
  lat          double precision,
  lon          double precision,
  battery      smallint,
  snr          real,
  rssi         real,
  size         smallint,
  raw          text,                              -- hex; null for carried entries
  result       text not null,
  via_src      integer,                           -- carried: the boat that carried it
  boat_id      uuid references public.boats(id) on delete set null,
  detail       jsonb
);

create index if not exists mesh_frames_time on public.mesh_frames (received_at desc);
create index if not exists mesh_frames_boat_time on public.mesh_frames (boat_id, received_at desc);
create index if not exists mesh_frames_src_time on public.mesh_frames (src, received_at desc);
create index if not exists mesh_frames_unknown on public.mesh_frames (src, received_at desc)
  where boat_id is null;

-- Accepted (or harmless) outcomes; everything else counts as rejected.
create or replace function public.mesh_result_ok(p_result text)
returns boolean language sql immutable as $$
  select p_result in ('ok', 'duplicate', 'ignored') or p_result like 'canceled:%';
$$;

create or replace function public.mesh_frames_resolve_boat()
returns trigger language plpgsql security definer set search_path = public as $$
begin
  if new.boat_id is null and new.src is not null then
    select id into new.boat_id from public.boats where mesh_src_id = new.src;
  end if;
  return new;
end $$;

drop trigger if exists mesh_frames_resolve_boat on public.mesh_frames;
create trigger mesh_frames_resolve_boat
  before insert on public.mesh_frames
  for each row execute function public.mesh_frames_resolve_boat();

-------------------------------------------------------------------------------
-- 3. Who is calling (console roles)
-------------------------------------------------------------------------------

create or replace function public.console_role()
returns text language sql stable security definer set search_path = public as $$
  select role from public.profiles
   where id = auth.uid() and role in ('land_admin', 'super_admin');
$$;

create or replace function public.console_village()
returns uuid language sql stable security definer set search_path = public as $$
  select village_id from public.profiles where id = auth.uid();
$$;

-- May the caller see / change this boat? (null boat: a board nobody registered)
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

create or replace function public.console_require(p_super boolean default false)
returns text language plpgsql stable security definer set search_path = public as $$
declare r text := public.console_role();
begin
  if r is null then raise exception 'not_an_admin' using errcode = '42501'; end if;
  if p_super and r <> 'super_admin' then raise exception 'super_admin_only' using errcode = '42501'; end if;
  return r;
end $$;

alter table public.mesh_frames enable row level security;
drop policy if exists "Frames readable by console admins" on public.mesh_frames;
create policy "Frames readable by console admins"
  on public.mesh_frames for select
  using (public.console_can_boat(boat_id));

revoke all on public.mesh_frames from anon, authenticated;
grant select on public.mesh_frames to authenticated;
grant all on public.mesh_frames to service_role;

-------------------------------------------------------------------------------
-- 4. Ingest side (service role): frame log, gateway heartbeat, pruning
-------------------------------------------------------------------------------

create or replace function public.mesh_prune_frames()
returns integer language plpgsql security definer set search_path = public as $$
declare
  v_days int;
  v_n    int;
begin
  select replace(value, '"', '')::int into v_days from public.app_settings where key = 'mesh_frames_keep_days';
  v_days := greatest(1, least(coalesce(v_days, 14), 365));
  delete from public.mesh_frames
   where id in (select id from public.mesh_frames
                 where received_at < now() - make_interval(days => v_days)
                 order by id limit 20000);
  get diagnostics v_n = row_count;
  return v_n;
end $$;

-- p_frames: [{rx_at, gateway_id, kind, src, seq, hops, ttl, flags, ts_device,
--             lat, lon, battery, snr, rssi, size, raw, result, via_src, detail}, ...]
create or replace function public.mesh_log_frames(p_frames jsonb)
returns integer language plpgsql security definer set search_path = public as $$
declare v_n int;
begin
  if p_frames is null or jsonb_typeof(p_frames) <> 'array' then return 0; end if;
  insert into public.mesh_frames (rx_at, gateway_id, kind, src, seq, hops, ttl, flags, ts_device,
                                  lat, lon, battery, snr, rssi, size, raw, result, via_src, detail)
  select f.rx_at, left(f.gateway_id, 64), f.kind, f.src, f.seq, f.hops, f.ttl, f.flags, f.ts_device,
         f.lat, f.lon, f.battery, f.snr, f.rssi, f.size, left(f.raw, 512),
         left(coalesce(f.result, 'unknown'), 80), f.via_src, f.detail
    from jsonb_to_recordset(p_frames) as f(
      rx_at timestamptz, gateway_id text, kind text, src integer, seq integer, hops smallint, ttl smallint,
      flags smallint, ts_device timestamptz, lat double precision, lon double precision, battery smallint,
      snr real, rssi real, size smallint, raw text, result text, via_src integer, detail jsonb)
   where f.kind in ('pos', 'sos', 'ack', 'cancel', 'relay', 'beacon', 'carried', 'bad')
   limit 2000;
  get diagnostics v_n = row_count;
  -- keep the log trimmed without a cron job
  if random() < 0.02 then perform public.mesh_prune_frames(); end if;
  return v_n;
end $$;

-- Like mesh_gateway_seen, plus the listener's stats (p_stats may be null).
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

-------------------------------------------------------------------------------
-- 5. Console functions (authenticated; each checks role and village)
-------------------------------------------------------------------------------

create or replace function public.admin_whoami()
returns jsonb language plpgsql stable security definer set search_path = public as $$
declare v jsonb;
begin
  select jsonb_build_object('id', p.id, 'display_name', p.display_name, 'email', p.email,
                            'role', p.role, 'village_id', p.village_id, 'village_name', v2.name,
                            'is_admin', p.role in ('land_admin', 'super_admin'))
    into v
    from public.profiles p left join public.villages v2 on v2.id = p.village_id
   where p.id = auth.uid();
  return coalesce(v, jsonb_build_object('is_admin', false));
end $$;

create or replace function public.admin_fleet()
returns table (
  id uuid, name text, registration_number text, device_id text, village_id uuid, village_name text,
  owner_id uuid, owner_name text, mesh_src_id integer, has_secret boolean, unpaired_at timestamptz,
  provisioned_at timestamptz, provisioned_by_name text, board_serial text, hw_revision text,
  firmware_version text, notes text, created_at timestamptz,
  live_lat double precision, live_lon double precision, live_battery integer, live_at timestamptz,
  last_frame_at timestamptz, last_kind text, last_result text, last_snr real, last_rssi real,
  last_hops smallint, last_via_src integer, last_gateway text, last_flags smallint, last_battery smallint,
  last_ok_at timestamptz, frames_24h bigint, rejected_24h bigint, carried_24h bigint
) language plpgsql stable security definer set search_path = public as $$
begin
  perform public.console_require();
  return query
  select b.id, b.name, b.registration_number, b.device_id, b.village_id, v.name,
         b.owner_id, coalesce(o.display_name, o.email), b.mesh_src_id, b.hmac_secret is not null, b.unpaired_at,
         b.provisioned_at, coalesce(pb.display_name, pb.email), b.board_serial, b.hw_revision,
         b.firmware_version, b.notes, b.created_at,
         l.lat, l.lon, l.battery_level, l.last_updated,
         lf.received_at, lf.kind, lf.result, lf.snr, lf.rssi, lf.hops, lf.via_src, lf.gateway_id, lf.flags, lf.battery,
         lok.received_at,
         coalesce(agg.n, 0), coalesce(agg.rejected, 0), coalesce(agg.carried, 0)
    from public.boats b
    left join public.villages v on v.id = b.village_id
    left join public.profiles o on o.id = b.owner_id
    left join public.profiles pb on pb.id = b.provisioned_by
    left join public.boat_live_locations l on l.boat_id = b.id
    left join lateral (select f.* from public.mesh_frames f
                        where f.boat_id = b.id order by f.received_at desc limit 1) lf on true
    left join lateral (select f.received_at from public.mesh_frames f
                        where f.boat_id = b.id and public.mesh_result_ok(f.result)
                        order by f.received_at desc limit 1) lok on true
    left join lateral (select count(*) as n,
                              count(*) filter (where not public.mesh_result_ok(f.result)) as rejected,
                              count(*) filter (where f.kind = 'carried') as carried
                         from public.mesh_frames f
                        where f.boat_id = b.id and f.received_at > now() - interval '24 hours') agg on true
   where public.console_can_boat(b.id)
   order by b.name;
end $$;

-- p: {name, registration_number, village_id, owner_id, device_id, board_serial, hw_revision, notes}
create or replace function public.admin_save_boat(p_id uuid, p jsonb)
returns uuid language plpgsql security definer set search_path = public as $$
declare
  r       text := public.console_require();
  v_id    uuid := p_id;
  v_name  text := nullif(trim(p->>'name'), '');
  v_vil   uuid := nullif(p->>'village_id', '')::uuid;
begin
  if v_name is null then raise exception 'name_required'; end if;
  if r = 'land_admin' then
    v_vil := public.console_village();          -- village admins work in their own village
    if v_id is not null and not public.console_can_boat(v_id) then
      raise exception 'not_your_village' using errcode = '42501';
    end if;
  end if;
  if v_id is null then
    insert into public.boats (name, registration_number, village_id, owner_id, device_id,
                              board_serial, hw_revision, notes)
    values (v_name, nullif(trim(p->>'registration_number'), ''), v_vil,
            nullif(p->>'owner_id', '')::uuid, nullif(trim(p->>'device_id'), ''),
            nullif(trim(p->>'board_serial'), ''), nullif(trim(p->>'hw_revision'), ''),
            nullif(p->>'notes', ''))
    returning id into v_id;
  else
    update public.boats
       set name = v_name,
           registration_number = nullif(trim(p->>'registration_number'), ''),
           village_id = coalesce(v_vil, village_id),
           owner_id = case when p ? 'owner_id' then nullif(p->>'owner_id', '')::uuid else owner_id end,
           device_id = nullif(trim(p->>'device_id'), ''),
           board_serial = nullif(trim(p->>'board_serial'), ''),
           hw_revision = nullif(trim(p->>'hw_revision'), ''),
           notes = nullif(p->>'notes', '')
     where id = v_id;
    if not found then raise exception 'boat_not_found'; end if;
  end if;
  return v_id;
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

-- The console makes the 16-byte secret in the browser (as provision_boat.py does),
-- stores it here, then writes the same pair to the board over USB.
create or replace function public.admin_provision_boat(p_boat_id uuid, p_src integer, p_secret_hex text)
returns integer language plpgsql security definer set search_path = public as $$
declare v_src int := p_src;
begin
  perform public.console_require();
  if p_boat_id is null or not public.console_can_boat(p_boat_id) then
    raise exception 'not_your_village' using errcode = '42501';
  end if;
  if v_src is null then v_src := public.admin_next_mesh_src(); end if;
  perform public.mesh_provision_boat(p_boat_id, v_src, p_secret_hex);
  update public.boats set provisioned_at = now(), provisioned_by = auth.uid() where id = p_boat_id;
  return v_src;
end $$;

create or replace function public.admin_unpair_boat(p_boat_id uuid)
returns void language plpgsql security definer set search_path = public as $$
begin
  perform public.console_require();
  if p_boat_id is null or not public.console_can_boat(p_boat_id) then
    raise exception 'not_your_village' using errcode = '42501';
  end if;
  update public.boats set hmac_secret = null, unpaired_at = now() where id = p_boat_id;
end $$;

-- Boards land hears whose mesh id no boat has.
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

-- One row per SOS (mesh: boat + seq; phone: sender + moment), not per receiver.
create or replace function public.admin_sos_feed(p_limit integer default 50)
returns table (event_key text, origin text, boat_id uuid, boat_name text, village_id uuid, mesh_seq integer,
               created_at timestamptz, lat double precision, lon double precision, reason smallint,
               hops smallint, gateway_id text, trigger_name text, receivers bigint, accepted bigint,
               status text, ack_status smallint, acked_at timestamptz, acked_by_name text)
language plpgsql stable security definer set search_path = public as $$
begin
  perform public.console_require();
  return query
  with s as (
    select x.*,
           case when x.origin = 'mesh' and x.boat_id is not null and x.mesh_seq is not null
                then 'm:' || x.boat_id || ':' || x.mesh_seq
                else 'p:' || x.sender_id || ':' || floor(extract(epoch from x.created_at))::bigint end as k
      from public.sos_signals x
  ), visible as (
    select s.* from s
     left join public.profiles sp on sp.id = s.sender_id
     where (s.boat_id is not null and public.console_can_boat(s.boat_id))
        or (s.boat_id is null and (public.console_role() = 'super_admin'
                                   or sp.village_id = public.console_village()))
  )
  select g.k, min(g.origin), (array_agg(g.boat_id))[1], min(b.name), (array_agg(b.village_id))[1], min(g.mesh_seq),
         min(g.created_at), (array_agg(g.lat))[1], (array_agg(g.long))[1], max(g.reason), max(g.mesh_hops),
         max(g.gateway_id), max(coalesce(tp.display_name, tp.email)),
         count(*), count(*) filter (where g.status = 'accepted'),
         case when bool_or(g.status in ('active', 'pending', 'accepted')) then 'active'
              when bool_or(g.status = 'false_alarm') then 'false_alarm'
              when bool_or(g.status = 'resolved') then 'resolved'
              when bool_or(g.status = 'canceled') then 'canceled'
              else max(g.status) end,
         max(g.ack_status), max(g.acked_at), max(coalesce(ap.display_name, ap.email))
    from visible g
    left join public.boats b on b.id = g.boat_id
    left join public.profiles tp on tp.id = g.trigger_user_id
    left join public.profiles ap on ap.id = g.acked_by
   group by g.k
   order by min(g.created_at) desc
   limit greatest(1, least(coalesce(p_limit, 50), 500));
end $$;

-- p_ack: 1 help sent, 2 resolved, 3 false alarm
create or replace function public.admin_set_sos_ack(p_event_key text, p_ack integer)
returns integer language plpgsql security definer set search_path = public as $$
declare
  parts  text[] := string_to_array(p_event_key, ':');
  v_n    int;
  v_boat uuid;
begin
  perform public.console_require();
  if p_ack not in (1, 2, 3) then raise exception 'bad_ack'; end if;
  if coalesce(array_length(parts, 1), 0) <> 3 or parts[1] not in ('m', 'p') then
    raise exception 'bad_event_key';
  end if;
  if parts[1] = 'm' then
    v_boat := parts[2]::uuid;
    if not public.console_can_boat(v_boat) then raise exception 'not_your_village' using errcode = '42501'; end if;
    update public.sos_signals
       set ack_status = p_ack, acked_at = now(), acked_by = auth.uid(),
           status = case p_ack when 2 then 'resolved' when 3 then 'false_alarm' else status end
     where origin = 'mesh' and boat_id = v_boat and mesh_seq = parts[3]::int
       and status <> 'canceled';
  else
    if public.console_role() <> 'super_admin' and not exists (
         select 1 from public.profiles where id = parts[2]::uuid and village_id = public.console_village()) then
      raise exception 'not_your_village' using errcode = '42501';
    end if;
    update public.sos_signals
       set ack_status = p_ack, acked_at = now(), acked_by = auth.uid(),
           status = case p_ack when 2 then 'resolved' when 3 then 'false_alarm' else status end
     where sender_id = parts[2]::uuid
       and floor(extract(epoch from created_at))::bigint = parts[3]::bigint
       and status <> 'canceled';
  end if;
  get diagnostics v_n = row_count;
  return v_n;
end $$;

-- Location history for the map and playback (boat_logs is members-only otherwise).
create or replace function public.admin_boat_logs(p_boat_ids uuid[], p_from timestamptz, p_to timestamptz)
returns table (boat_id uuid, lat double precision, lon double precision, recorded_at timestamptz,
               battery_level integer, speed double precision, heading double precision,
               mesh_hops smallint, via_mesh_src integer, source text)
language plpgsql stable security definer set search_path = public as $$
begin
  perform public.console_require();
  if p_to - p_from > interval '31 days' then raise exception 'range_too_long'; end if;
  return query
  select l.boat_id, l.lat, l.lon, l.recorded_at, l.battery_level, l.speed, l.heading,
         l.mesh_hops, l.via_mesh_src, l.source
    from public.boat_logs l
   where l.recorded_at between p_from and p_to
     and (p_boat_ids is null or l.boat_id = any (p_boat_ids))
     and public.console_can_boat(l.boat_id)
   order by l.recorded_at
   limit 50000;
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

-------------------------------------------------------------------------------
-- 6. Grants
-------------------------------------------------------------------------------

do $$
declare f text;
begin
  foreach f in array array[
    'mesh_log_frames(jsonb)',
    'mesh_gateway_heartbeat(text,integer,integer,jsonb)',
    'mesh_prune_frames()'
  ] loop
    execute format('revoke all on function public.%s from public, anon, authenticated', f);
    execute format('grant execute on function public.%s to service_role', f);
  end loop;
  foreach f in array array[
    'admin_whoami()', 'admin_fleet()', 'admin_save_boat(uuid,jsonb)', 'admin_next_mesh_src()',
    'admin_provision_boat(uuid,integer,text)', 'admin_unpair_boat(uuid)', 'admin_unknown_sources(integer)',
    'admin_save_gateway(text,jsonb)', 'admin_sos_feed(integer)', 'admin_set_sos_ack(text,integer)',
    'admin_boat_logs(uuid[],timestamptz,timestamptz)', 'admin_save_settings(jsonb)',
    'console_role()', 'console_village()', 'console_can_boat(uuid)', 'console_require(boolean)'
  ] loop
    execute format('revoke all on function public.%s from public, anon', f);
    execute format('grant execute on function public.%s to authenticated, service_role', f);
  end loop;
end $$;

-------------------------------------------------------------------------------
-- 7. Realtime for the console's live views
-------------------------------------------------------------------------------

do $$
declare t text;
begin
  if exists (select 1 from pg_publication where pubname = 'supabase_realtime') then
    foreach t in array array['mesh_frames', 'mesh_gateways', 'boat_live_locations'] loop
      if not exists (select 1 from pg_publication_tables
                      where pubname = 'supabase_realtime' and schemaname = 'public' and tablename = t) then
        execute format('alter publication supabase_realtime add table public.%I', t);
      end if;
    end loop;
  end if;
end $$;

commit;

-- v11: mesh protocol v3 ingest.
--
-- The land gateway (SX1302 + Raspberry Pi listener) posts every frame it hears
-- to the `mesh-ingest` Edge function, which calls the functions below with the
-- service role. Boats never talk to the database directly.
--
--   * boat_logs gets mesh metadata (seq, hops, which boat carried it, gateway, SNR).
--   * sos_signals mesh dedup becomes per receiver (v10's index allowed only one
--     row per SOS, but sos_signals keeps one row per receiver).
--   * mesh_gateways: registry + last-seen for each land gateway.
--   * Service-role-only functions: record a location, ingest an SOS, cancel an
--     SOS, read a boat's secret, provision a boat, mark a gateway seen.
--
-- Revert: backend/migration_reverts/revert_schema-v11.sql

begin;

-------------------------------------------------------------------------------
-- 1. boat_logs: mesh metadata
-------------------------------------------------------------------------------

alter table public.boat_logs
  add column if not exists source        text not null default 'app'
    check (source in ('app', 'mesh')),
  add column if not exists mesh_seq      integer
    check (mesh_seq is null or (mesh_seq >= 0 and mesh_seq <= 65535)),
  add column if not exists mesh_hops     smallint,
  add column if not exists via_mesh_src  integer,          -- boat that carried it; null = heard directly
  add column if not exists gateway_id    text,
  add column if not exists rx_snr        real,
  add column if not exists ts_device     timestamptz;

create index if not exists boat_logs_boat_time
  on public.boat_logs (boat_id, recorded_at desc);

create index if not exists boat_logs_mesh_seq
  on public.boat_logs (boat_id, mesh_seq)
  where source = 'mesh';

-------------------------------------------------------------------------------
-- 2. sos_signals: per-receiver mesh dedup, reason, gateway
-------------------------------------------------------------------------------

alter table public.sos_signals
  add column if not exists reason      smallint,
  add column if not exists gateway_id  text;

drop index if exists public.sos_dedup;
create unique index if not exists sos_dedup_receiver
  on public.sos_signals (boat_id, mesh_seq, receiver_id)
  where origin = 'mesh';

-------------------------------------------------------------------------------
-- 3. mesh_gateways
-------------------------------------------------------------------------------

create table if not exists public.mesh_gateways (
  id            text primary key,                         -- BOATNODE_GATEWAY_ID on the Pi
  mesh_src      integer unique
    check (mesh_src is null or (mesh_src >= 65520 and mesh_src <= 65534)),
  name          text,
  last_seen     timestamptz,
  frames_total  bigint not null default 0
);

alter table public.mesh_gateways enable row level security;

drop policy if exists "Gateways readable by land admins" on public.mesh_gateways;
create policy "Gateways readable by land admins"
  on public.mesh_gateways for select
  using (exists (select 1 from public.profiles p
                  where p.id = auth.uid()
                    and p.role in ('land_admin', 'super_admin')));

-------------------------------------------------------------------------------
-- 4. mesh_record_location: one location (own, or carried by a neighbour)
-------------------------------------------------------------------------------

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

-------------------------------------------------------------------------------
-- 5. mesh_ingest_sos: a verified SOS (the Edge function checked the signature)
--    Rows go to the nearest boats' owners (as broadcast_sos does) and to the
--    village's land users/admins. Returns the ack status to send back.
-------------------------------------------------------------------------------

create or replace function public.mesh_ingest_sos(
  p_src                 integer,
  p_seq                 integer,
  p_lat                 double precision,
  p_lon                 double precision,
  p_battery             integer,
  p_reason              integer,
  p_trigger_short_id    integer,
  p_hops                integer,
  p_gateway             text
) returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
  v_boat      public.boats%rowtype;
  v_lat       double precision := p_lat;
  v_lon       double precision := p_lon;
  v_trigger   uuid;
  v_count     int;
  v_radius    int;
  v_inserted  int := 0;
  v_ack       smallint;
  v_existing  boolean;
begin
  select * into v_boat from public.boats where mesh_src_id = p_src;
  if v_boat.id is null then
    return jsonb_build_object('status', 'unknown_boat');
  end if;
  if v_boat.owner_id is null then
    return jsonb_build_object('status', 'no_owner');
  end if;

  -- A retry repeats the same seq; an older seq is a replay.
  if v_boat.last_sos_seq is not null and v_boat.last_sos_seq > 0
     and p_seq <> v_boat.last_sos_seq
     and ((v_boat.last_sos_seq - p_seq + 65536) % 65536) between 1 and 32767 then
    return jsonb_build_object('status', 'seq_regress');
  end if;

  select exists (select 1 from public.sos_signals
                  where boat_id = v_boat.id and origin = 'mesh' and mesh_seq = p_seq)
    into v_existing;

  -- No GPS fix in the SOS: use the boat's last known position.
  if v_lat is null or v_lon is null or (v_lat = 0 and v_lon = 0) then
    select lat, lon into v_lat, v_lon from public.boat_live_locations where boat_id = v_boat.id;
  end if;
  v_lat := coalesce(v_lat, 0);
  v_lon := coalesce(v_lon, 0);

  if p_trigger_short_id is not null and p_trigger_short_id > 0 then
    select id into v_trigger from public.profiles where user_short_id = p_trigger_short_id;
  end if;

  select replace(value, '"', '')::int into v_count from public.app_settings where key = 'sos_broadcast_count';
  select replace(value, '"', '')::int into v_radius from public.app_settings where key = 'sos_search_radius_meters';
  v_count  := coalesce(v_count, 5);
  v_radius := coalesce(v_radius, 5000);

  with nearby as (
    select b.owner_id as receiver
      from public.boat_live_locations bll
      join public.boats b on b.id = bll.boat_id
     where b.owner_id is not null and b.owner_id <> v_boat.owner_id
       and (v_lat <> 0 or v_lon <> 0)
       and 6371000 * acos(least(1.0, greatest(-1.0,
             cos(radians(v_lat)) * cos(radians(bll.lat)) * cos(radians(bll.lon) - radians(v_lon)) +
             sin(radians(v_lat)) * sin(radians(bll.lat))))) <= v_radius
     order by 6371000 * acos(least(1.0, greatest(-1.0,
             cos(radians(v_lat)) * cos(radians(bll.lat)) * cos(radians(bll.lon) - radians(v_lon)) +
             sin(radians(v_lat)) * sin(radians(bll.lat)))))
     limit v_count
  ), land as (
    select p.id as receiver
      from public.profiles p
     where v_boat.village_id is not null
       and p.village_id = v_boat.village_id
       and p.role in ('land_user', 'land_admin')
       and p.id <> v_boat.owner_id
  ), receivers as (
    select receiver from nearby
    union
    select receiver from land
  ), all_receivers as (
    select receiver from receivers
    union all
    -- nobody nearby and no land contacts: keep a record against the owner
    select v_boat.owner_id where not exists (select 1 from receivers)
  ), ins as (
    insert into public.sos_signals (sender_id, receiver_id, boat_id, lat, long, status,
                                    origin, mesh_seq, mesh_hops, trigger_user_short_id,
                                    trigger_user_id, reason, gateway_id, ack_status)
    select v_boat.owner_id, r.receiver, v_boat.id, v_lat, v_lon, 'active',
           'mesh', p_seq, p_hops,
           case when v_trigger is not null then p_trigger_short_id end,
           v_trigger, p_reason, p_gateway, 0
      from all_receivers r
    on conflict (boat_id, mesh_seq, receiver_id) where origin = 'mesh' do nothing
    returning 1
  )
  select count(*) into v_inserted from ins;

  update public.boats
     set last_sos_seq = p_seq
   where id = v_boat.id
     and (last_sos_seq is null or last_sos_seq = 0
          or ((p_seq - last_sos_seq + 65536) % 65536) between 1 and 32767);

  select coalesce(max(ack_status), 0) into v_ack
    from public.sos_signals
   where boat_id = v_boat.id and origin = 'mesh' and mesh_seq = p_seq;

  return jsonb_build_object(
    'status', case when v_existing then 'duplicate' else 'ok' end,
    'receivers', v_inserted,
    'ack_status', v_ack);
end $$;

-------------------------------------------------------------------------------
-- 6. mesh_cancel_sos
-------------------------------------------------------------------------------

create or replace function public.mesh_cancel_sos(p_src integer, p_cancel_seq integer)
returns integer
language plpgsql
security definer
set search_path = public
as $$
declare
  v_boat uuid;
  v_n    int;
begin
  select id into v_boat from public.boats where mesh_src_id = p_src;
  if v_boat is null then
    return 0;
  end if;
  update public.sos_signals
     set status = 'canceled'
   where boat_id = v_boat and origin = 'mesh' and mesh_seq = p_cancel_seq
     and status in ('active', 'pending', 'accepted');
  get diagnostics v_n = row_count;
  return v_n;
end $$;

-------------------------------------------------------------------------------
-- 7. Secrets and provisioning (service role only)
-------------------------------------------------------------------------------

create or replace function public.mesh_boat_secret(p_src integer)
returns text
language sql
security definer
set search_path = public
as $$
  select encode(hmac_secret, 'hex') from public.boats
   where mesh_src_id = p_src and hmac_secret is not null and unpaired_at is null;
$$;

create or replace function public.mesh_provision_boat(
  p_boat_id     uuid,
  p_src         integer,
  p_secret_hex  text
) returns integer
language plpgsql
security definer
set search_path = public
as $$
begin
  if p_src is null or p_src < 1 or p_src > 65519 then
    raise exception 'mesh_src_out_of_range';
  end if;
  if p_secret_hex !~ '^[0-9a-fA-F]{32}$' then
    raise exception 'secret_must_be_32_hex_chars';
  end if;
  if exists (select 1 from public.boats where mesh_src_id = p_src and id <> p_boat_id) then
    raise exception 'mesh_src_in_use';
  end if;
  update public.boats
     set mesh_src_id = p_src,
         hmac_secret = decode(p_secret_hex, 'hex'),
         last_sos_seq = 0,
         unpaired_at = null
   where id = p_boat_id;
  if not found then
    raise exception 'boat_not_found';
  end if;
  return p_src;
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

-- Only the Edge function (service role) may call these.
do $$
declare f text;
begin
  foreach f in array array[
    'mesh_record_location(integer,integer,double precision,double precision,integer,double precision,double precision,timestamptz,integer,integer,text,real)',
    'mesh_ingest_sos(integer,integer,double precision,double precision,integer,integer,integer,integer,text)',
    'mesh_cancel_sos(integer,integer)',
    'mesh_boat_secret(integer)',
    'mesh_provision_boat(uuid,integer,text)',
    'mesh_gateway_seen(text,integer,integer)'
  ] loop
    execute format('revoke all on function public.%s from public, anon, authenticated', f);
    execute format('grant execute on function public.%s to service_role', f);
  end loop;
end $$;

commit;

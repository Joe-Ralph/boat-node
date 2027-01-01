-- Schema v15: an SOS that two Pis bring, or that comes late
--
--   * Two Pis that post the same SOS in the same moment no longer get in each other's way: one at a time for each boat.
--   * A cancel is remembered, so a call that reaches land after its cancel is stored as canceled.
--   * sos_signals.sent_at: when the boat made the call. A Pi without internet can bring it much later.
--
-- Needs v11 and v12. Apply it before the new mesh-ingest is deployed; the one before goes on working with it.
-- If v11 is ever run again after it, run this again too. To run v12 again, revert this first.
-- Revert: backend/migration_reverts/revert_schema-v15.sql (deploy the mesh-ingest from before it, or the new one: both work)

begin;
set local lock_timeout = '5s';

alter table public.sos_signals add column if not exists sent_at timestamptz;

create table if not exists public.mesh_sos_cancels (
  boat_id      uuid not null references public.boats(id) on delete cascade,
  mesh_seq     integer not null,
  sent_at      timestamptz,                               -- the time in the cancel; null: the boat didn't know it
  received_at  timestamptz not null default now(),
  primary key (boat_id, mesh_seq)
);
alter table public.mesh_sos_cancels enable row level security;      -- no policies: only the functions below use it
revoke all on public.mesh_sos_cancels from anon, authenticated;

-- Another argument: with the old one still there, a call without it would fit both.
drop function if exists public.mesh_ingest_sos(integer, integer, double precision, double precision, integer, integer, integer, integer, text);
drop function if exists public.mesh_cancel_sos(integer, integer);
drop function if exists public.admin_sos_feed(integer);

create or replace function public.mesh_ingest_sos(
  p_src                 integer,
  p_seq                 integer,
  p_lat                 double precision,
  p_lon                 double precision,
  p_battery             integer,
  p_reason              integer,
  p_trigger_short_id    integer,
  p_hops                integer,
  p_gateway             text,
  p_sent_at             timestamptz default null      -- the time in the call; null: that boat didn't know it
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
  v_canceled  boolean;
  v_closed    boolean;
begin
  -- Two Pis can post the same call at the same moment. One at a time for each boat, and what the other one wrote counts.
  select id into v_boat.id from public.boats where mesh_src_id = p_src;
  if v_boat.id is not null then
    perform pg_advisory_xact_lock(hashtextextended('mesh_sos:' || v_boat.id::text, 0));
  end if;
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

  -- The cancel can be here first, by another Pi. It counts for what was sent before it. Where a time is missing, only
  -- for an hour: better a call too many on the screen than one too few.
  select exists (select 1 from public.mesh_sos_cancels c
                  where c.boat_id = v_boat.id and c.mesh_seq = p_seq
                    and case when p_sent_at is null or c.sent_at is null then c.received_at > now() - interval '1 hour'
                             else p_sent_at <= c.sent_at and c.received_at > now() - interval '2 days' end)
    into v_canceled;

  -- Land has closed this one already. A copy that comes later must not open it again, not even for boats that are near now.
  select exists (select 1 from public.sos_signals
                  where boat_id = v_boat.id and origin = 'mesh' and mesh_seq = p_seq
                    and status in ('resolved', 'false_alarm', 'canceled'))
    into v_closed;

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
                                    trigger_user_id, reason, gateway_id, ack_status, sent_at)
    select v_boat.owner_id, r.receiver, v_boat.id, v_lat, v_lon,
           case when v_canceled then 'canceled' else 'active' end,
           'mesh', p_seq, p_hops,
           case when v_trigger is not null then p_trigger_short_id end,
           v_trigger, p_reason, p_gateway, 0, p_sent_at
      from all_receivers r
     where not v_closed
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
    'status', case when v_canceled then 'canceled:0' when v_existing then 'duplicate' else 'ok' end,
    'receivers', v_inserted,
    'ack_status', v_ack);
end $$;

create or replace function public.mesh_cancel_sos(p_src integer, p_cancel_seq integer, p_sent_at timestamptz default null)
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
  perform pg_advisory_xact_lock(hashtextextended('mesh_sos:' || v_boat::text, 0));
  insert into public.mesh_sos_cancels (boat_id, mesh_seq, sent_at) values (v_boat, p_cancel_seq, p_sent_at)
  on conflict (boat_id, mesh_seq) do update
     set sent_at = case when excluded.sent_at is null or mesh_sos_cancels.sent_at is null then null
                        else greatest(mesh_sos_cancels.sent_at, excluded.sent_at) end,
         received_at = now();
  delete from public.mesh_sos_cancels where received_at < now() - interval '2 days';
  update public.sos_signals
     set status = 'canceled'
   where boat_id = v_boat and origin = 'mesh' and mesh_seq = p_cancel_seq
     and status in ('active', 'pending', 'accepted');
  get diagnostics v_n = row_count;
  return v_n;
end $$;

-- As before, with the time the call was sent.
create or replace function public.admin_sos_feed(p_limit integer default 50)
returns table (event_key text, origin text, boat_id uuid, boat_name text, village_id uuid, mesh_seq integer,
               created_at timestamptz, lat double precision, lon double precision, reason smallint,
               hops smallint, gateway_id text, trigger_name text, receivers bigint, accepted bigint,
               status text, ack_status smallint, acked_at timestamptz, acked_by_name text,
               sent_at timestamptz)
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
         max(g.ack_status), max(g.acked_at), max(coalesce(ap.display_name, ap.email)),
         min(g.sent_at)
    from visible g
    left join public.boats b on b.id = g.boat_id
    left join public.profiles tp on tp.id = g.trigger_user_id
    left join public.profiles ap on ap.id = g.acked_by
   group by g.k
   order by min(g.created_at) desc
   limit greatest(1, least(coalesce(p_limit, 50), 500));
end $$;

revoke all on function public.mesh_ingest_sos(integer, integer, double precision, double precision, integer, integer, integer, integer, text, timestamptz) from public, anon, authenticated;
grant execute on function public.mesh_ingest_sos(integer, integer, double precision, double precision, integer, integer, integer, integer, text, timestamptz) to service_role;
revoke all on function public.mesh_cancel_sos(integer, integer, timestamptz) from public, anon, authenticated;
grant execute on function public.mesh_cancel_sos(integer, integer, timestamptz) to service_role;
revoke all on function public.admin_sos_feed(integer) from public, anon;
grant execute on function public.admin_sos_feed(integer) to authenticated, service_role;

commit;

-- Reverts supabase_schema-v12.sql (admin console). Drops the frame log.
begin;

do $$
declare t text;
begin
  if exists (select 1 from pg_publication where pubname = 'supabase_realtime') then
    foreach t in array array['mesh_frames', 'mesh_gateways', 'boat_live_locations'] loop
      if exists (select 1 from pg_publication_tables
                  where pubname = 'supabase_realtime' and schemaname = 'public' and tablename = t) then
        execute format('alter publication supabase_realtime drop table public.%I', t);
      end if;
    end loop;
  end if;
end $$;

drop function if exists public.admin_save_settings(jsonb);
drop function if exists public.admin_boat_logs(uuid[], timestamptz, timestamptz);
drop function if exists public.admin_set_sos_ack(text, integer);
drop function if exists public.admin_sos_feed(integer);
drop function if exists public.admin_save_gateway(text, jsonb);
drop function if exists public.admin_unknown_sources(integer);
drop function if exists public.admin_unpair_boat(uuid);
drop function if exists public.admin_provision_boat(uuid, integer, text);
drop function if exists public.admin_next_mesh_src();
drop function if exists public.admin_save_boat(uuid, jsonb);
drop function if exists public.admin_fleet();
drop function if exists public.admin_whoami();
drop function if exists public.mesh_gateway_heartbeat(text, integer, integer, jsonb);
drop function if exists public.mesh_log_frames(jsonb);
drop function if exists public.mesh_prune_frames();

drop table if exists public.mesh_frames;
drop function if exists public.mesh_frames_resolve_boat();
drop function if exists public.mesh_result_ok(text);
drop function if exists public.console_require(boolean);
drop function if exists public.console_can_boat(uuid);
drop function if exists public.console_village();
drop function if exists public.console_role();

delete from public.app_settings where key in ('mesh_frames_keep_days', 'console_online_minutes',
  'console_offline_minutes', 'console_gateway_down_minutes', 'console_sos_sound');

alter table public.sos_signals drop column if exists acked_by;
alter table public.mesh_gateways
  drop column if exists lat, drop column if exists lon, drop column if exists village_id,
  drop column if exists notes, drop column if exists listener_version, drop column if exists config,
  drop column if exists stats, drop column if exists stats_at, drop column if exists spool_pending,
  drop column if exists uplink_failures, drop column if exists last_error, drop column if exists created_at;
alter table public.boats
  drop column if exists board_serial, drop column if exists hw_revision, drop column if exists firmware_version,
  drop column if exists notes, drop column if exists provisioned_at, drop column if exists provisioned_by;

commit;

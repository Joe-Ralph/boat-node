-- Revert v11 (mesh v3 ingest).
begin;
drop function if exists public.mesh_gateway_seen(text, integer, integer);
drop function if exists public.mesh_provision_boat(uuid, integer, text);
drop function if exists public.mesh_boat_secret(integer);
drop function if exists public.mesh_cancel_sos(integer, integer);
drop function if exists public.mesh_ingest_sos(integer, integer, double precision, double precision, integer, integer, integer, integer, text);
drop function if exists public.mesh_record_location(integer, integer, double precision, double precision, integer, double precision, double precision, timestamptz, integer, integer, text, real);
drop table if exists public.mesh_gateways;
drop index if exists public.sos_dedup_receiver;
create unique index if not exists sos_dedup on public.sos_signals (boat_id, mesh_seq) where origin = 'mesh';
alter table public.sos_signals drop column if exists gateway_id, drop column if exists reason;
drop index if exists public.boat_logs_mesh_seq;
drop index if exists public.boat_logs_boat_time;
alter table public.boat_logs
  drop column if exists ts_device, drop column if exists rx_snr, drop column if exists gateway_id,
  drop column if exists via_mesh_src, drop column if exists mesh_hops, drop column if exists mesh_seq,
  drop column if exists source;
commit;

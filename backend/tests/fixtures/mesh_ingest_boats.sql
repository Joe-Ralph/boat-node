-- Boats the mesh-ingest integration test expects: 101 (bench key) and 102; 100 stays unknown.
insert into public.villages (id, name, district) values ('a0000000-0000-0000-0000-000000000001', 'Bench', 'Bench');
insert into auth.users (id, email) values ('b0000000-0000-0000-0000-0000000000f1', 'owner@bench'),
  ('b0000000-0000-0000-0000-0000000000f2', 'land1@bench'), ('b0000000-0000-0000-0000-0000000000f3', 'land2@bench');
update public.profiles set role = 'owner', village_id = 'a0000000-0000-0000-0000-000000000001'
 where id = 'b0000000-0000-0000-0000-0000000000f1';
-- two land users, so an SOS has two receivers
update public.profiles set role = 'land_user', village_id = 'a0000000-0000-0000-0000-000000000001'
 where id in ('b0000000-0000-0000-0000-0000000000f2', 'b0000000-0000-0000-0000-0000000000f3');
insert into public.boats (id, name, owner_id, village_id) values
  ('c0000000-0000-0000-0000-000000000101', 'Bench 101', 'b0000000-0000-0000-0000-0000000000f1', 'a0000000-0000-0000-0000-000000000001'),
  ('c0000000-0000-0000-0000-000000000102', 'Bench 102', 'b0000000-0000-0000-0000-0000000000f1', 'a0000000-0000-0000-0000-000000000001');
select public.mesh_provision_boat('c0000000-0000-0000-0000-000000000101', 101, '426f61744e6f646542656e63684b6579');
select public.mesh_provision_boat('c0000000-0000-0000-0000-000000000102', 102, '00000000000000000000000000000102');

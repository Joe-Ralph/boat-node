-- Schema v16: cancelling the phone's SOS leaves the box's SOS alone
--
-- An SOS from a boat's box carries the boat owner as its sender, as an SOS from the owner's phone does. cancel_sos (v7)
-- took away both, so an owner who ended a call on the phone also ended the one the box had made.
-- The box ends its own call, with its button.
--
-- Needs v10. The app works with and without it.
-- Revert: backend/migration_reverts/revert_schema-v16.sql

create or replace function cancel_sos()
returns void
language plpgsql
security definer
as $$
declare
  requester_id uuid;
begin
  requester_id := auth.uid();

  if requester_id is null then raise exception 'Not authenticated'; end if;

  delete from public.sos_signals
   where sender_id = requester_id and origin is distinct from 'mesh';
end;
$$;

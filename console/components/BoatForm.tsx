'use client';
import { useState } from 'react';
import { useData, useLive } from '@/lib/data/context.tsx';
import { Q } from '@/lib/data/queries.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { NO_VILLAGE } from '@/lib/village.ts';
import type { BoatFields, FleetBoat } from '@/lib/types.ts';

const clean = (s: string) => s.trim();

export default function BoatForm({ boat, onSaved, onCancel, submitLabel = 'Save' }: {
  boat: FleetBoat | null; onSaved: (id: string) => void; onCancel?: () => void; submitLabel?: string;
}) {
  const { source, me, village: picked } = useData();
  const villages = useLive(Q.villages);
  const people = useLive(Q.people);
  const village = me?.role === 'land_admin' ? me.village_id ?? '' : picked && picked !== NO_VILLAGE ? picked : '';
  const [f, setF] = useState<Required<BoatFields>>({
    name: boat?.name ?? '', registration_number: boat?.registration_number ?? '', village_id: boat?.village_id ?? village,
    owner_id: boat?.owner_id ?? '', device_id: boat?.device_id ?? '', board_serial: boat?.board_serial ?? '',
    hw_revision: boat?.hw_revision ?? '', notes: boat?.notes ?? '',
  });
  const [err, setErr] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const set = (k: keyof BoatFields) => (e: React.ChangeEvent<HTMLInputElement | HTMLSelectElement | HTMLTextAreaElement>) => setF({ ...f, [k]: e.target.value });
  const owners = (people.data ?? []).filter((p) => !f.village_id || p.village_id === f.village_id || p.id === f.owner_id);

  const submit = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!clean(f.name)) { setErr('The boat needs a name.'); return; }
    setBusy(true); setErr(null);
    try {
      const out: BoatFields = Object.fromEntries(Object.entries(f).map(([k, v]) => [k, clean(v)])) as unknown as BoatFields;
      onSaved(await source.saveBoat(boat?.id ?? null, out));
    } catch (x) { setErr(friendlyError(x)); } finally { setBusy(false); }
  };

  return (
    <form className="card pad stack" onSubmit={submit} aria-label={boat ? `Edit ${boat.name}` : 'New boat'}>
      <div className="grid2">
        <label className="field">Boat name<input value={f.name} onChange={set('name')} required autoComplete="off" /></label>
        <label className="field">Registration number<input value={f.registration_number} onChange={set('registration_number')} placeholder="e.g. TN-15-MM-2041" autoComplete="off" /></label>
        <label className="field">Village
          <select value={f.village_id} onChange={set('village_id')} disabled={me?.role === 'land_admin'}>
            <option value="">Choose…</option>
            {(villages.data ?? []).map((v) => <option key={v.id} value={v.id}>{v.name}</option>)}
          </select>
          {me?.role === 'land_admin' ? <span className="hint">Village admins add boats to their own village.</span> : null}
        </label>
        <label className="field">Owner
          <select value={f.owner_id} onChange={set('owner_id')}>
            <option value="">No owner yet</option>
            {owners.map((p) => <option key={p.id} value={p.id}>{p.display_name ?? p.email ?? p.id}</option>)}
          </select>
          <span className="hint">The owner and crew get this boat&apos;s SOS on their phones.</span>
        </label>
        <label className="field">Device id<input value={f.device_id} onChange={set('device_id')} className="mono" placeholder="the phone app's device id, if paired" autoComplete="off" /></label>
        <label className="field">Board serial<input value={f.board_serial} onChange={set('board_serial')} className="mono" placeholder="sticker on the board" autoComplete="off" /></label>
        <label className="field">Hardware<input value={f.hw_revision} onChange={set('hw_revision')} placeholder="e.g. V3, V2" autoComplete="off" /></label>
      </div>
      <label className="field">Notes<textarea value={f.notes} onChange={set('notes')} /></label>
      {err ? <p className="banner error" role="alert">{err}</p> : null}
      <div className="row">
        <button className="btn primary" type="submit" disabled={busy}>{busy ? 'Saving…' : submitLabel}</button>
        {onCancel ? <button className="btn" type="button" onClick={onCancel}>Cancel</button> : null}
      </div>
    </form>
  );
}

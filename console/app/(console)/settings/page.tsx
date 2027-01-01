'use client';
import { useEffect, useState } from 'react';
import { useData } from '@/lib/data/context.tsx';
import { friendlyError } from '@/lib/data/source.ts';
import { useAlarm } from '@/components/Alarm.tsx';
import { PageHead } from '@/components/ui.tsx';
import VillageAdmins from '@/components/VillageAdmins.tsx';
import type { Settings } from '@/lib/types.ts';

type NumKey = Exclude<keyof Settings, 'console_sos_sound' | 'mesh_shared_key'>;
const NUMS: { k: NumKey; label: string; hint: string; min: number; max: number; unit: string }[] = [
  { k: 'mesh_frames_keep_days', label: 'Keep the frame log for', hint: 'Older frames are deleted. Positions on the map history are kept separately.', min: 1, max: 90, unit: 'days' },
  { k: 'console_online_minutes', label: 'A boat is online if heard within', hint: 'Boats send a position every 2 minutes.', min: 1, max: 120, unit: 'minutes' },
  { k: 'console_offline_minutes', label: 'A boat is offline after', hint: 'Between the two it shows as stale.', min: 2, max: 1440, unit: 'minutes' },
  { k: 'console_gateway_down_minutes', label: 'A gateway is down after', hint: 'Listeners report every minute.', min: 1, max: 60, unit: 'minutes' },
  { k: 'sos_broadcast_count', label: 'Alert this many nearby people for a mesh SOS', hint: 'Besides the owner, crew and village admins.', min: 1, max: 50, unit: 'people' },
  { k: 'sos_search_radius_meters', label: 'Look for nearby people within', hint: '', min: 100, max: 100000, unit: 'metres' },
];

export default function SettingsPage() {
  const { settings, source, me } = useData();
  const alarm = useAlarm();
  const [f, setF] = useState<Settings>(settings);
  const [msg, setMsg] = useState<{ ok: boolean; text: string } | null>(null);
  const [busy, setBusy] = useState(false);
   
  useEffect(() => { setF(settings); }, [settings]);
  const canEdit = me?.role === 'super_admin';

  const save = async (e: React.FormEvent) => {
    e.preventDefault();
    for (const n of NUMS) {
      const x = f[n.k];
      if (!Number.isInteger(x) || x < n.min || x > n.max) { setMsg({ ok: false, text: `${n.label}: pick ${n.min} to ${n.max} ${n.unit}.` }); return; }
    }
    if (f.console_offline_minutes <= f.console_online_minutes) { setMsg({ ok: false, text: 'Offline has to be later than online.' }); return; }
    const changed = Object.fromEntries(Object.entries(f).filter(([k, v]) => settings[k as keyof Settings] !== v));
    if (!Object.keys(changed).length) { setMsg({ ok: true, text: 'Nothing changed.' }); return; }
    setBusy(true); setMsg(null);
    try { await source.saveSettings(changed); setMsg({ ok: true, text: 'Saved.' }); } catch (x) { setMsg({ ok: false, text: friendlyError(x) }); } finally { setBusy(false); }
  };

  return (
    <>
      <PageHead title="Settings" sub={canEdit ? 'For every village.' : 'Only a super admin can change these.'} />
      <form className="card pad stack" onSubmit={save} aria-label="Console settings">
        <div className="grid2">
          {NUMS.map((n) => (
            <label key={n.k} className="field">{n.label}
              <span className="row" style={{ gap: 8, flexWrap: 'nowrap' }}>
                <input type="number" min={n.min} max={n.max} step={1} value={f[n.k]} disabled={!canEdit} style={{ maxWidth: 140 }}
                       onChange={(e) => setF({ ...f, [n.k]: e.target.value === '' ? NaN : Number(e.target.value) })} />
                <span className="muted">{n.unit}</span>
              </span>
              {n.hint ? <span className="hint">{n.hint}</span> : null}
            </label>
          ))}
        </div>
        <label className="row" style={{ gap: 8 }}>
          <input type="checkbox" checked={f.console_sos_sound} disabled={!canEdit} onChange={(e) => setF({ ...f, console_sos_sound: e.target.checked })} />
          Sound an alarm in the console for a new SOS
        </label>
        {msg ? <p role={msg.ok ? 'status' : 'alert'} className={msg.ok ? 'notice' : 'banner error'}>{msg.text}</p> : null}
        {canEdit ? <div className="row"><button className="btn primary" type="submit" disabled={busy}>{busy ? 'Saving…' : 'Save settings'}</button></div> : null}
      </form>
      {canEdit ? <VillageAdmins /> : null}
      <section className="card pad stack" aria-labelledby="dev-h">
        <h2 id="dev-h">On this device</h2>
        <p className="muted">Browser notifications: {alarm.notifications === 'granted' ? 'on' : alarm.notifications === 'denied' ? 'blocked in the browser settings' : alarm.notifications === 'unsupported' ? 'not available in this browser' : 'off'}.</p>
        <div className="row">
          {alarm.notifications === 'default' ? <button className="btn" type="button" onClick={alarm.askNotifications}>Turn on notifications</button> : null}
          <button className="btn" type="button" onClick={alarm.test}>Test the alarm</button>
        </div>
      </section>
    </>
  );
}

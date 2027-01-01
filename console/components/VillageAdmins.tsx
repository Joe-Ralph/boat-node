'use client';
// Who may sign in to the console, and for which village. Super admins only.
import { useState } from 'react';
import { useData, useLive } from '@/lib/data/context.tsx';
import { Q } from '@/lib/data/queries.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { useVillages } from '@/lib/data/views.ts';
import { ErrorNote, Loading } from '@/components/ui.tsx';
import type { Admin } from '@/lib/types.ts';

export default function VillageAdmins() {
  const { source } = useData();
  const admins = useLive(Q.admins);
  const { list: villages, nameOf } = useVillages();
  const [email, setEmail] = useState('');
  const [villageId, setVillageId] = useState('');
  const [busy, setBusy] = useState(false);
  const [msg, setMsg] = useState<{ ok: boolean; text: string } | null>(null);
  const who = (a: Admin) => a.display_name || a.email || 'this person';

  const run = async (f: () => Promise<void>, done: string) => {
    setBusy(true); setMsg(null);
    try { await f(); setMsg({ ok: true, text: done }); return true; } catch (x) { setMsg({ ok: false, text: friendlyError(x) }); return false; } finally { setBusy(false); }
  };
  const appoint = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!email.trim()) { setMsg({ ok: false, text: 'Type the email address they sign in to the app with.' }); return; }
    if (!villageId) { setMsg({ ok: false, text: 'Pick a village.' }); return; }
    if (await run(() => source.appointAdmin(email.trim(), villageId), `${email.trim()} is now the admin of ${nameOf(villageId) ?? 'the village'}.`)) setEmail('');
  };
  const remove = (a: Admin) => {
    if (!window.confirm(`Take the admin role from ${who(a)}? They can't open this console any more. They stay a land user in the app.`)) return;
    void run(() => source.removeAdmin(a.id), `${who(a)} is no longer an admin.`);
  };

  return (
    <section className="card pad stack" aria-labelledby="admins-h">
      <div><h2 id="admins-h">Admins</h2>
        <p className="muted">A village admin sees and changes the boats of one village. Only a super admin appoints them.</p></div>
      <ErrorNote error={admins.error} />
      {admins.data ? (
        <div className="tablebox"><table className="t">
          <thead><tr><th scope="col">Name</th><th scope="col">Signs in with</th><th scope="col">Admin of</th><th scope="col"><span className="sr-only">Change</span></th></tr></thead>
          <tbody>
            {admins.data.map((a) => (
              <tr key={a.id}>
                <td>{a.display_name || '—'}</td>
                <td>{a.email ?? '—'}</td>
                <td>{a.role === 'super_admin' ? 'Every village' : a.village_name ?? 'No village set'}</td>
                <td>{a.role === 'land_admin' ? <button className="btn quiet-danger" type="button" disabled={busy} aria-label={`Remove ${who(a)}`} onClick={() => remove(a)}>Remove</button> : null}</td>
              </tr>
            ))}
          </tbody>
        </table></div>
      ) : admins.loading ? <Loading what="admins" /> : null}
      <form className="stack" onSubmit={appoint} aria-label="Appoint a village admin">
        <div className="grid2">
          <label className="field">Email address
            <input type="email" value={email} onChange={(e) => setEmail(e.target.value)} autoComplete="off" />
            <span className="hint">The one they sign in to the app with. They sign up there first.</span>
          </label>
          <label className="field">Village
            <select value={villageId} onChange={(e) => setVillageId(e.target.value)}>
              <option value="">Pick a village</option>
              {villages.map((v) => <option key={v.id} value={v.id}>{v.name}</option>)}
            </select>
            <span className="hint">To move an admin, appoint them again for the other village.</span>
          </label>
        </div>
        {msg ? <p role={msg.ok ? 'status' : 'alert'} className={msg.ok ? 'notice' : 'banner error'}>{msg.text}</p> : null}
        <div className="row"><button className="btn" type="submit" disabled={busy}>Appoint village admin</button></div>
      </form>
    </section>
  );
}

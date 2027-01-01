'use client';
import Link from 'next/link';
import { useEffect, useState } from 'react';
import { useData, useSos } from '@/lib/data/context.tsx';
import { useFleetView, useVillages } from '@/lib/data/views.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { useAlarm } from '@/components/Alarm.tsx';
import { ACK_LABEL, SOS_REASON } from '@/lib/frames.ts';
import { ago } from '@/lib/status.ts';
import { when } from '@/lib/format.ts';
import { lateBy, sentAt } from '@/lib/sos.ts';
import { inVillage } from '@/lib/village.ts';
import { Chip, ErrorNote, Loading, PageHead } from '@/components/ui.tsx';
import type { SosEvent } from '@/lib/types.ts';

const STATUS: Record<string, { text: string; tone: 'ok' | 'warn' | 'bad' | 'mute' }> = {
  active: { text: 'Active', tone: 'bad' }, resolved: { text: 'Resolved', tone: 'ok' }, false_alarm: { text: 'False alarm', tone: 'mute' },
  canceled: { text: 'Canceled by the boat', tone: 'mute' },
};

function SosCard({ e }: { e: SosEvent }) {
  const { source, now } = useData();
  const villages = useVillages();
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const mark = async (ack: 1 | 2 | 3) => {
    if (ack !== 1 && !window.confirm(`Mark the SOS from ${e.boat_name ?? 'this boat'} as ${ACK_LABEL[ack].toLowerCase()}? It leaves the active list.`)) return;
    setBusy(true); setErr(null);
    try { await source.setSosAck(e.event_key, ack); } catch (x) { setErr(friendlyError(x)); } finally { setBusy(false); }
  };
  const ack = e.ack_status ?? 0;
  const late = lateBy(e);
  return (
    <section className="card pad stack" style={{ borderColor: 'var(--sos)', borderWidth: 2 }} aria-labelledby={`sos-${e.event_key}`}>
      <div className="row between">
        <h2 id={`sos-${e.event_key}`}>SOS from {e.boat_name ?? 'unknown boat'}</h2>
        <Chip tone="bad">{SOS_REASON[e.reason ?? 0] ?? 'Reason not given'}</Chip>
      </div>
      {late ? <p className="notice">This call is from {when(sentAt(e), now)}. It reached land {late} minutes later, because the gateway that heard it had no internet. The boat may be somewhere else by now.</p> : null}
      <dl className="facts">
        <div><dt>Sent</dt><dd>{when(sentAt(e), now)} ({ago(sentAt(e), now)})</dd></div>
        <div><dt>Village</dt><dd>{villages.nameOf(e.village_id) ?? 'none set'}</dd></div>
        <div><dt>Came by</dt><dd>{e.origin === 'phone_direct' ? 'the phone app' : `${e.hops ? `${e.hops} hops` : 'direct'}${e.gateway_id ? ` to ${e.gateway_id}` : ''}`}</dd></div>
        <div><dt>Position</dt><dd className="mono">{e.lat != null && e.lon != null ? `${e.lat.toFixed(5)}, ${e.lon.toFixed(5)}` : 'none'}</dd></div>
        <div><dt>People alerted</dt><dd>{e.receivers}{e.accepted ? `, ${e.accepted} responding` : ''}</dd></div>
        <div><dt>Answer to the boat</dt><dd>{ACK_LABEL[ack]}{e.acked_by_name ? ` · ${e.acked_by_name}` : ''}{e.acked_at ? `, ${ago(e.acked_at, now)}` : ''}</dd></div>
      </dl>
      <div className="row">
        <button className="btn danger" type="button" disabled={busy || ack >= 1} onClick={() => mark(1)}>{ack >= 1 ? 'Help sent' : 'Mark help sent'}</button>
        <button className="btn" type="button" disabled={busy} onClick={() => mark(2)}>Resolved</button>
        <button className="btn" type="button" disabled={busy} onClick={() => mark(3)}>False alarm</button>
        {e.lat != null && e.boat_id ? <Link className="btn" href={`/map?boat=${e.boat_id}`}>Show on map</Link> : null}
      </div>
      <p className="muted small">The boat&apos;s board stops resending once land answers. These marks tell your team where the rescue stands.</p>
      {err ? <p className="banner error" role="alert">{err}</p> : null}
    </section>
  );
}

export default function Sos() {
  const { data, error, loading } = useSos(100);
  const { now, village, me } = useData();
  const villages = useVillages();
  const v = useFleetView();
  const alarm = useAlarm();
  const { sounding, silence } = alarm;
  // Opening this page counts as seeing the alarm.
  useEffect(() => { if (sounding) silence(); }, [sounding, silence]);
  if (loading && !data) return <Loading what="SOS" />;
  const active = (data ?? []).filter((e) => e.status === 'active');
  const past = (data ?? []).filter((e) => e.status !== 'active' && inVillage(village, e.village_id));
  return (
    <>
      <PageHead title="SOS" sub={`${active.length ? `${active.length} active` : 'No active SOS'}${village ? ' in any village' : ''}`}>
        <button className="btn" type="button" onClick={alarm.test}>Test the alarm</button>
        {alarm.notifications === 'default' ? <button className="btn" type="button" onClick={alarm.askNotifications}>Turn on notifications</button> : null}
      </PageHead>
      <ErrorNote error={error} />
      {alarm.notifications === 'denied' ? <p className="notice">This browser blocks notifications from the console, so a new SOS only sounds while this tab is open.</p> : null}
      {active.map((e) => <SosCard key={e.event_key} e={e} />)}
      {!active.length ? <div className="card empty">No boat is asking for help right now.</div> : null}
      <section className="card stack" style={{ paddingTop: 16 }} aria-labelledby="hist-h">
        <h2 id="hist-h" style={{ padding: '0 18px' }}>Earlier SOS</h2>
        {past.length ? (
          <div className="tablebox"><table className="t">
            <thead><tr><th>When</th><th>Boat</th><th>Reason</th><th>Outcome</th><th>Marked by</th></tr></thead>
            <tbody>{past.map((e) => (
              <tr key={e.event_key}>
                <td>{when(sentAt(e), now)}{lateBy(e) ? <span className="sub">came {lateBy(e)} min late</span> : null}</td>
                <td>{e.boat_id ? <Link href={`/boats/${e.boat_id}`}>{e.boat_name ?? 'boat'}</Link> : e.boat_name ?? '—'}<span className="sub">{e.origin === 'mesh' ? 'mesh' : 'phone'}</span></td>
                <td>{SOS_REASON[e.reason ?? 0]}</td>
                <td><Chip tone={STATUS[e.status]?.tone ?? 'mute'}>{STATUS[e.status]?.text ?? e.status}</Chip></td>
                <td>{e.acked_by_name ?? '—'}</td>
              </tr>))}
            </tbody>
          </table></div>
        ) : <div className="empty">None yet.</div>}
      </section>
      <p className="muted small">{v.all.length} boats watched. {me?.role === 'land_admin' ? 'SOS from boats outside your village don\'t show here.' : village ? `Active SOS show from every village. The list above is only for ${villages.shown}.` : ''}</p>
    </>
  );
}

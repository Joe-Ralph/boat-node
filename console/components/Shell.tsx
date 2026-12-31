'use client';
import Link from 'next/link';
import { usePathname, useRouter } from 'next/navigation';
import { useEffect } from 'react';
import { useData, useGateways } from '@/lib/data/context.tsx';
import { useFleetView, useVillages } from '@/lib/data/views.ts';
import { NO_VILLAGE } from '@/lib/village.ts';
import { AlarmProvider, useAlarm } from './Alarm.tsx';
import { SOS_REASON } from '@/lib/frames.ts';
import { ago } from '@/lib/status.ts';

const NAV = [
  { href: '/', label: 'Overview' },
  { href: '/boats', label: 'Boats' },
  { href: '/gateways', label: 'Gateways' },
  { href: '/frames', label: 'Live frames' },
  { href: '/sos', label: 'SOS' },
  { href: '/map', label: 'Map' },
  { href: '/settings', label: 'Settings' },
];
const TABS = [
  { href: '/', label: 'Overview' }, { href: '/boats', label: 'Boats' }, { href: '/frames', label: 'Frames' },
  { href: '/sos', label: 'SOS' }, { href: '/map', label: 'Map' },
];
const isOn = (path: string, href: string) => (href === '/' ? path === '/' : path === href || path.startsWith(href + '/'));

function Logo() {
  return (
    <svg width="28" height="28" viewBox="0 0 28 28" aria-hidden="true">
      <circle cx="14" cy="14" r="13" fill="#0B5CAD" />
      <path d="M7 17c2.5 2 4.5 2 7 0s4.5-2 7 0M14 6v8l5 2" fill="none" stroke="#fff" strokeWidth="2" strokeLinecap="round" />
    </svg>
  );
}

/** Which village the screens show. Super admins only: the database gives village admins their own. */
function VillagePicker({ id }: { id: string }) {
  const { me, village, pickVillage } = useData();
  const { list } = useVillages();
  const { all } = useFleetView();
  const { data: gws } = useGateways();
  const loose = village === NO_VILLAGE || all.some((b) => b.village_id == null) || (gws ?? []).some((g) => g.village_id == null);
  const gone = !!village && village !== NO_VILLAGE && list.length > 0 && !list.some((v) => v.id === village);
  useEffect(() => { if (gone) pickVillage(null); }, [gone, pickVillage]);
  if (me?.role !== 'super_admin') return null;
  return (
    <label className="village" htmlFor={id}><span>Village</span>
      <select id={id} value={village ?? ''} onChange={(e) => pickVillage(e.target.value || null)}>
        <option value="">Every village</option>
        {list.map((v) => <option key={v.id} value={v.id}>{v.name}</option>)}
        {loose ? <option value={NO_VILLAGE}>No village set</option> : null}
      </select>
    </label>
  );
}

function Frame({ children }: { children: React.ReactNode }) {
  const path = usePathname() || '/';
  const router = useRouter();
  const { me, demo, source, now } = useData();
  const { boats, loading } = useFleetView();
  const villages = useVillages();
  const alarm = useAlarm();
  const sosCount = alarm.active.length;
  const title = NAV.find((n) => isOn(path, n.href))?.label ?? 'Console';
  const roleText = me?.role === 'super_admin' ? 'Super admin' : me?.role === 'land_admin' ? `Village admin · ${me.village_name ?? 'your village'}` : '';
  const signOut = async () => { await source.signOut(); router.push('/login'); };
  const sos = alarm.sounding ?? alarm.active[0] ?? null;

  if (me && !me.is_admin) {
    return (
      <main className="main" style={{ maxWidth: 560, margin: '10vh auto' }}>
        <h1>Not a console admin</h1>
        <p className="muted">This account can&apos;t open the BoatNode console. A super admin can make it a village admin in Supabase.</p>
        <button className="btn" type="button" onClick={signOut}>Sign out</button>
      </main>
    );
  }

  return (
    <div className="shell">
      <nav className="side" aria-label="Main">
        <div className="brand"><Logo /><div><b>Neduvaai</b><span>BoatNode console</span></div></div>
        <VillagePicker id="village-side" />
        <div className="nav">
          {NAV.map((n) => (
            <Link key={n.href} href={n.href} aria-current={isOn(path, n.href) ? 'page' : undefined}>
              {n.label}
              {n.href === '/boats' && !loading ? <span className="count">{boats.length}</span> : null}
              {n.href === '/sos' && sosCount ? <span className="alert">{sosCount}</span> : null}
            </Link>
          ))}
        </div>
        <div className="who">
          {me?.display_name ?? me?.email ?? '…'}<span>{roleText}</span>
          {demo ? <span>Demo data</span> : <button type="button" onClick={signOut}>Sign out</button>}
        </div>
      </nav>

      <div style={{ flex: 1, minWidth: 0 }}>
        <header className="topbar">
          <div><div className="t-sub">Neduvaai · {villages.shown}</div><div className="t-title">{title}</div></div>
          <div className="row" style={{ gap: 6 }}>
            <VillagePicker id="village-top" /><Link href="/gateways">Gateways</Link><Link href="/settings">Settings</Link>
          </div>
        </header>
        <main className="main" id="main">
          {demo ? <div className="banner demo" role="note"><strong>Demo data.</strong> A simulated Chinnamuttam fleet; nothing here reaches Supabase or a boat.</div> : null}
          {sos && path !== '/sos' ? (
            <div className={`banner sos${alarm.sounding ? ' pulse' : ''}`} role="alert">
              <strong>SOS from {sos.boat_name ?? 'unknown boat'}{villages.nameOf(sos.village_id) ? `, ${villages.nameOf(sos.village_id)}` : ''}</strong>
              <span style={{ flex: '1 1 240px' }}>{SOS_REASON[sos.reason ?? 0] ?? 'Reason not given'} · {sos.hops ? `${sos.hops} hops` : 'direct'} · {ago(sos.created_at, now)}</span>
              {alarm.sounding ? <button className="btn" type="button" onClick={alarm.silence} style={{ borderColor: '#fff' }}>Silence alarm</button> : null}
              <Link className="btn" href="/sos">Open SOS</Link>
            </div>
          ) : null}
          {children}
        </main>
        <nav className="tabs" aria-label="Main">
          {TABS.map((t) => (
            <Link key={t.href} href={t.href} aria-current={isOn(path, t.href) ? 'page' : undefined}>
              <span className={`dot${t.href === '/sos' && sosCount ? ' alert' : ''}`} />{t.label}
            </Link>
          ))}
        </nav>
      </div>
    </div>
  );
}

export default function Shell({ children }: { children: React.ReactNode }) {
  return <AlarmProvider><Frame>{children}</Frame></AlarmProvider>;
}

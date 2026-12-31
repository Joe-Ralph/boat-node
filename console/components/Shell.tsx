'use client';
import Link from 'next/link';
import { usePathname, useRouter } from 'next/navigation';
import { useData, useFleet } from '@/lib/data/context.tsx';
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

function Frame({ children }: { children: React.ReactNode }) {
  const path = usePathname() || '/';
  const router = useRouter();
  const { me, demo, source, now } = useData();
  const { data: fleet } = useFleet();
  const alarm = useAlarm();
  const sosCount = alarm.active.length;
  const title = NAV.find((n) => isOn(path, n.href))?.label ?? 'Console';
  const roleText = me?.role === 'super_admin' ? 'Super admin · every village' : me?.role === 'land_admin' ? `Village admin · ${me.village_name ?? 'your village'}` : '';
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
        <div className="nav">
          {NAV.map((n) => (
            <Link key={n.href} href={n.href} aria-current={isOn(path, n.href) ? 'page' : undefined}>
              {n.label}
              {n.href === '/boats' && fleet ? <span className="count">{fleet.length}</span> : null}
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
          <div><div className="t-sub">Neduvaai · {me?.role === 'land_admin' ? me.village_name : 'All villages'}</div><div className="t-title">{title}</div></div>
          <div className="row" style={{ gap: 6 }}>
            <Link href="/gateways">Gateways</Link><Link href="/settings">Settings</Link>
          </div>
        </header>
        <main className="main" id="main">
          {demo ? <div className="banner demo" role="note"><strong>Demo data.</strong> A simulated Chinnamuttam fleet; nothing here reaches Supabase or a boat.</div> : null}
          {sos && path !== '/sos' ? (
            <div className={`banner sos${alarm.sounding ? ' pulse' : ''}`} role="alert">
              <strong>SOS from {sos.boat_name ?? 'unknown boat'}</strong>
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

'use client';
// A gateway's key: made in this browser, shown once, kept by the database only as its SHA-256.
import { useState } from 'react';
import { useData } from '@/lib/data/context.tsx';
import { friendlyError } from '@/lib/data/source.ts';
import { envLines, keyHash, newGatewayKey } from '@/lib/gateways.ts';
import { ago } from '@/lib/status.ts';
import { Chip } from '@/components/ui.tsx';
import type { Gateway, GatewayKey } from '@/lib/types.ts';

export default function GatewayKeyPanel({ g, keys, open, ready }: { g: Gateway; keys: GatewayKey[]; open: boolean; ready: boolean }) {
  const { source, now } = useData();
  const [made, setMade] = useState<string | null>(null);
  const [copied, setCopied] = useState(false);
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState<string | null>(null);
  const live = keys.filter((k) => !k.revoked_at);
  const used = live.find((k) => k.first_used_at), waiting = live.find((k) => !k.first_used_at);
  const name = g.name ?? g.id;

  const run = async (f: () => Promise<void>) => {
    setBusy(true); setErr(null);
    try { await f(); } catch (x) { setErr(friendlyError(x)); } finally { setBusy(false); }
  };
  const make = () => run(async () => {
    const key = newGatewayKey();
    await source.addGatewayKey(g.id, await keyHash(key), key.slice(-4));
    setMade(key); setCopied(false);
  });
  const cancel = () => {
    if (!window.confirm(`Cancel ${name}'s key? From now on land turns this Pi away: no positions and no SOS answers through it until you put a new key on it. The other gateways are not touched.`)) return;
    void run(async () => { await source.cancelGatewayKeys(g.id); setMade(null); });
  };
  const lines = made ? envLines(g.id, made, g.src_assigned ? g.mesh_src : g.src_reported ?? null) : '';
  const state = used ? { tone: 'ok' as const, text: 'Own key' }
    : waiting ? { tone: 'warn' as const, text: 'Key not used yet' }
    : g.own_key_only ? { tone: 'bad' as const, text: 'Cancelled' }
    : g.last_auth === 'shared' ? { tone: 'warn' as const, text: 'Shared key' } : { tone: 'mute' as const, text: 'No key' };

  return (
    <section className="stack" aria-label={`${name}'s key`} style={{ borderTop: '1px solid var(--line-soft)', paddingTop: 12 }}>
      <div className="row between">
        <div className="row" style={{ gap: 8 }}><h3>Key</h3><Chip tone={state.tone}>{state.text}</Chip>
          <span className="muted small">{used ? `ends in ${used.hint}, last used ${ago(used.last_used_at, now)}` : ''}{used && waiting ? '; ' : ''}{waiting ? `the one ending in ${waiting.hint} takes over once the Pi uses it` : ''}</span>
        </div>
        <div className="row" style={{ gap: 8 }}>
          <button className={`btn${open && !live.length && !made ? ' primary' : ''}`} type="button" disabled={busy || !ready} onClick={make}>{live.length || g.own_key_only ? 'Make a new key' : 'Make its key'}</button>
          {live.length || (g.last_auth === 'shared' && !g.own_key_only) ? <button className="btn quiet-danger" type="button" disabled={busy} onClick={cancel}>Cancel its key</button> : null}
        </div>
      </div>
      {!ready ? <p className="muted small">Keys work once the new mesh-ingest is deployed: no gateway has reported through it yet. With the old one a gateway that gets its own key would be cut off.</p> : null}
      {err ? <p className="banner error" role="alert">{err}</p> : null}
      {made ? (
        <div className="notice stack" role="status">
          <p><b>This key shows only now.</b> On the Pi, open <span className="mono">/etc/boatnode-gateway.env</span>, replace these lines, then run <span className="mono">sudo systemctl restart boatnode-gateway</span>.{used || g.last_auth === 'shared' ? ' Until then the Pi goes on with the key it has.' : ''}</p>
          <pre className="hex" style={{ margin: 0, whiteSpace: 'pre-wrap' }}>{lines}</pre>
          <div className="row">
            <button className="btn" type="button" onClick={() => { void navigator.clipboard?.writeText(lines).then(() => setCopied(true)); }}>{copied ? 'Copied' : 'Copy'}</button>
            <button className="btn" type="button" onClick={() => setMade(null)}>Done, hide it</button>
          </div>
        </div>
      ) : null}
    </section>
  );
}

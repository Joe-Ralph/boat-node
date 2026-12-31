'use client';
import { KIND_LABEL, flagNames, meshId, spacedHex, SOS_REASON, ACK_LABEL } from '@/lib/frames.ts';
import { clock, db, pct } from '@/lib/format.ts';
import { ResultChip } from './ui.tsx';
import type { MeshFrame } from '@/lib/types.ts';

function who(f: MeshFrame, nameOf: (src: number) => string) {
  if (f.src == null) return 'Unknown sender';
  return nameOf(f.src);
}

function path(f: MeshFrame, nameOf: (src: number) => string) {
  if (f.kind === 'carried' && f.via_src != null) return `via ${nameOf(f.via_src)}`;
  if (f.hops) return `${f.hops} hop${f.hops > 1 ? 's' : ''}`;
  return 'direct';
}

export function FrameTable({ frames, nameOf, selected, onSelect, showBoat = true, empty = 'No frames yet.' }: {
  frames: MeshFrame[]; nameOf: (src: number) => string; selected?: number | null; onSelect?: (f: MeshFrame) => void;
  showBoat?: boolean; empty?: string;
}) {
  if (!frames.length) return <div className="empty">{empty}</div>;
  return (
    <>
      <div className="tablebox only-wide">
        <table className="t">
          <thead><tr>
            <th>Time</th>{showBoat ? <th>Boat</th> : null}<th>Kind</th><th>Path</th><th>SNR / RSSI</th><th>Gateway</th><th>Land&apos;s result</th>
          </tr></thead>
          <tbody>
            {frames.map((f) => (
              <tr key={f.id} className={`${onSelect ? 'click' : ''}${selected === f.id ? ' sel' : ''}`}
                  onClick={onSelect ? () => onSelect(f) : undefined}
                  tabIndex={onSelect ? 0 : undefined}
                  onKeyDown={onSelect ? (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onSelect(f); } } : undefined}
                  aria-selected={onSelect ? selected === f.id : undefined}>
                <td className="mono">{clock(f.received_at, true)}</td>
                {showBoat ? <td>{who(f, nameOf)}<span className="sub">{f.src != null ? meshId(f.src) : '—'}</span></td> : null}
                <td>{KIND_LABEL[f.kind]}</td>
                <td>{path(f, nameOf)}</td>
                <td className="mono">{db(f.snr)} / {f.rssi ?? '—'}</td>
                <td>{f.gateway_id ?? '—'}</td>
                <td><ResultChip result={f.result} /></td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
      <div className="only-narrow">
        {frames.map((f) => (
          <button key={f.id} type="button" className={`card boatcard${selected === f.id ? ' sel' : ''}`} style={{ width: '100%', textAlign: 'left', font: 'inherit', cursor: onSelect ? 'pointer' : 'default' }}
                  onClick={onSelect ? () => onSelect(f) : undefined}>
            <span className="row between"><b>{showBoat ? who(f, nameOf) : KIND_LABEL[f.kind]}</b><span className="mono small">{clock(f.received_at, true)}</span></span>
            <span className="row between"><span className="muted small">{showBoat ? `${KIND_LABEL[f.kind]} · ` : ''}{path(f, nameOf)} · SNR {db(f.snr)}</span><ResultChip result={f.result} /></span>
          </button>
        ))}
      </div>
    </>
  );
}

export function FrameInspector({ f, nameOf, onClose }: { f: MeshFrame; nameOf: (src: number) => string; onClose?: () => void }) {
  const d = (f.detail ?? {}) as Record<string, unknown>;
  const rows: [string, React.ReactNode][] = [
    ['Sender', f.src != null ? `${nameOf(f.src)} (${meshId(f.src)})` : 'Unknown'],
    ['Kind', KIND_LABEL[f.kind]],
    ['Received', `${clock(f.received_at, true)}${f.gateway_id ? ` at ${f.gateway_id}` : ''}`],
    ['Sequence', f.seq ?? '—'],
    ['Hops / TTL', `${f.hops ?? '—'} / ${f.ttl ?? '—'}`],
    ['Flags', flagNames(f.flags).join(', ') || 'none'],
    ['Position', f.lat != null && f.lon != null ? `${f.lat.toFixed(5)}, ${f.lon.toFixed(5)}` : 'none'],
    ['Battery', pct(f.battery)],
    ['SNR / RSSI', `${db(f.snr)} dB / ${f.rssi ?? '—'} dBm`],
    ['Size', f.size != null ? `${f.size} bytes` : '—'],
  ];
  if (f.via_src != null) rows.push(['Carried by', nameOf(f.via_src)]);
  if (f.kind === 'sos' && typeof d.reason === 'number') rows.push(['SOS reason', SOS_REASON[d.reason] ?? String(d.reason)]);
  if (typeof d.receivers === 'number') rows.push(['People alerted', d.receivers as number]);
  if (typeof d.ack_status === 'number') rows.push(['Answer sent', ACK_LABEL[d.ack_status] ?? String(d.ack_status)]);
  if (typeof d.cancel_seq === 'number') rows.push(['Cancels SOS', `#${d.cancel_seq}`]);
  if (typeof d.reason === 'string') rows.push(['Why', d.reason as string]);
  return (
    <section className="card pad stack" aria-label="Frame details">
      <div className="row between"><h2>Frame #{f.id}</h2>{onClose ? <button className="btn" type="button" onClick={onClose}>Close</button> : null}</div>
      <ResultChip result={f.result} />
      <dl className="facts">{rows.map(([k, v]) => <div key={k}><dt>{k}</dt><dd>{v}</dd></div>)}</dl>
      {f.raw ? <><h3>Raw bytes</h3><div className="hex">{spacedHex(f.raw)}</div></> : null}
    </section>
  );
}

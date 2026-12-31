'use client';
// SNR of a boat's own frames over the last 24 hours, with the line above which SF9 is reliable.
import { SNR_RELIABLE_DB } from '@/lib/diagnose.ts';
import { clock } from '@/lib/format.ts';
import type { MeshFrame } from '@/lib/types.ts';

const W = 640, H = 180, L = 40, R = 12, T = 12, B = 26;

export default function LinkChart({ frames, now }: { frames: MeshFrame[]; now: number }) {
  const from = now - 24 * 3600 * 1000;
  const pts = frames.filter((f) => f.kind !== 'carried' && f.snr != null && Date.parse(f.received_at) >= from)
    .map((f) => ({ t: Date.parse(f.received_at), snr: f.snr!, bad: f.result !== 'ok' && f.result !== 'duplicate' }));
  if (!pts.length) return <div className="empty">No signal readings from this boat in 24 hours.</div>;
  const lo = Math.min(-15, ...pts.map((p) => p.snr)), hi = Math.max(10, ...pts.map((p) => p.snr));
  const x = (t: number) => L + ((t - from) / (now - from)) * (W - L - R);
  const y = (v: number) => T + ((hi - v) / (hi - lo)) * (H - T - B);
  const ticks = [-12.5, SNR_RELIABLE_DB, 0, 10].filter((v) => v >= lo && v <= hi);
  const hours = [0, 6, 12, 18, 24].map((h) => from + h * 3600000);
  const weak = pts.filter((p) => p.snr < SNR_RELIABLE_DB).length;
  return (
    <figure style={{ margin: 0 }}>
      <svg viewBox={`0 0 ${W} ${H}`} width="100%" role="img" aria-label={`Signal to noise over 24 hours: ${pts.length} readings, ${weak} below the reliable line`}>
        <rect x={L} y={y(SNR_RELIABLE_DB)} width={W - L - R} height={Math.max(0, y(lo) - y(SNR_RELIABLE_DB))} fill="#FFF8EA" />
        {ticks.map((v) => (
          <g key={v}>
            <line x1={L} x2={W - R} y1={y(v)} y2={y(v)} stroke={v === SNR_RELIABLE_DB ? '#C77700' : '#DFE5EC'} strokeDasharray={v === SNR_RELIABLE_DB ? '4 4' : undefined} />
            <text x={L - 6} y={y(v) + 4} textAnchor="end" fontSize="11" fill="#4A5B6C">{v}</text>
          </g>
        ))}
        {hours.map((t) => <text key={t} x={x(t)} y={H - 6} textAnchor="middle" fontSize="11" fill="#4A5B6C">{clock(t)}</text>)}
        {pts.map((p, i) => <circle key={i} cx={x(p.t)} cy={y(p.snr)} r={3} fill={p.bad ? '#D92D20' : p.snr < SNR_RELIABLE_DB ? '#C77700' : '#0B5CAD'} />)}
      </svg>
      <figcaption className="muted small">SNR in dB. Above the dashed line ({SNR_RELIABLE_DB} dB) frames land reliably; SF9 stops decoding near −12.5 dB. Red dots were rejected.</figcaption>
    </figure>
  );
}

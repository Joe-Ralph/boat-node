// Small shared pieces.
import type { Tone } from '@/lib/frames.ts';
import { resultLabel } from '@/lib/frames.ts';
import { STATE_LABEL, type BoatState } from '@/lib/status.ts';

export function Chip({ tone, children, title }: { tone: Tone; children: React.ReactNode; title?: string }) {
  return <span className={`chip ${tone}`} title={title}>{children}</span>;
}

export function ResultChip({ result }: { result: string }) {
  const r = resultLabel(result);
  return <Chip tone={r.tone} title={result}>{r.text}</Chip>;
}

export function StateChip({ state }: { state: BoatState }) {
  const s = STATE_LABEL[state];
  return <Chip tone={s.tone}>{s.text}</Chip>;
}

export const TONE_DOT: Record<Tone, string> = { ok: '#1E8F55', warn: '#C77700', bad: '#D92D20', mute: '#8A97A6' };

export function PageHead({ title, sub, children }: { title: string; sub?: React.ReactNode; children?: React.ReactNode }) {
  return (
    <div className="row between" style={{ alignItems: 'flex-end' }}>
      <div><h1>{title}</h1>{sub ? <p className="muted" style={{ marginTop: 4 }}>{sub}</p> : null}</div>
      {children ? <div className="row">{children}</div> : null}
    </div>
  );
}

export function Loading({ what }: { what: string }) {
  return <div className="card empty" role="status">Loading {what}…</div>;
}

export function ErrorNote({ error }: { error: string | null }) {
  return error ? <div className="banner error" role="alert">{error}</div> : null;
}

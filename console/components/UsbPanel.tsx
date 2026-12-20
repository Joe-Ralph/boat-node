'use client';
// Read a board over USB and give it its mesh id and secret, the same steps as
// firmware/tools/provision_boat.py: land first, then the board. The secret is
// made here in the browser and is never shown or logged.
import { useEffect, useRef, useState } from 'react';
import { useData } from '@/lib/data/context.tsx';
import { friendlyError } from '@/lib/data/source.ts';
import { demoBoard } from '@/lib/data/demo.ts';
import {
  newSecretHex, openWebSerial, readId, readStatus, webSerialSupported, writeProvision,
  type BoardStatus, type LineTransport,
} from '@/lib/serial.ts';
import { meshId } from '@/lib/frames.ts';
import { Chip } from './ui.tsx';
import type { FleetBoat } from '@/lib/types.ts';

type Port = LineTransport & { label: string };

export default function UsbPanel({ boat, onDone, mode = 'both' }: { boat: FleetBoat | null; onDone?: (src: number) => void; mode?: 'read' | 'both' }) {
  const { source, demo } = useData();
  const [port, setPort] = useState<Port | null>(null);
  const [busy, setBusy] = useState<string | null>(null);
  const [status, setStatus] = useState<BoardStatus | null>(null);
  const [boardId, setBoardId] = useState<number | null>(null);
  const [msg, setMsg] = useState<{ tone: 'ok' | 'bad' | 'warn'; text: string } | null>(null);
  const [supported, setSupported] = useState(false);
  const portRef = useRef<Port | null>(null);
  portRef.current = port;

   
  useEffect(() => { setSupported(webSerialSupported()); }, []);
  useEffect(() => () => { void portRef.current?.close(); }, []);

  const run = async (label: string, fn: () => Promise<void>) => {
    setBusy(label); setMsg(null);
    try { await fn(); } catch (e) { setMsg({ tone: 'bad', text: friendlyError(e) }); } finally { setBusy(null); }
  };

  const connect = (simulated: boolean) => run('Connecting…', async () => {
    const p = simulated ? demoBoard(boat?.mesh_src_id ?? 1) : await openWebSerial();
    setPort(p);
    await read(p);
  });

  const read = async (p: Port) => {
    const st = await readStatus(p);
    if (st && st.supported) { setStatus(st); setBoardId(st.id); return; }
    setStatus(st);
    const id = await readId(p);
    setBoardId(id);
    if (id == null) throw new Error('The board did not answer. Check the cable and that it runs the BoatNode v3 firmware, then reconnect.');
  };

  const provision = () => run('Provisioning…', async () => {
    if (!port || !boat) return;
    const secret = newSecretHex();
    const src = await source.provisionBoat(boat.id, boat.mesh_src_id, secret);   // land first
    const r = await writeProvision(port, src, secret);                          // then the board
    if (r !== 'ok') {
      throw new Error(`Land saved mesh id ${src} but the board answered "${r}". Press Provision again; it replaces both.`);
    }
    setMsg({ tone: 'ok', text: `Done. ${boat.name} is mesh id ${meshId(src)}. The board restarts and should show on land within 2 minutes.` });
    setBoardId(src);
    onDone?.(src);
    await new Promise((res) => setTimeout(res, 2500));
    try { await read(port); } catch { /* still restarting */ }
  });

  const disconnect = async () => { await port?.close(); setPort(null); setStatus(null); setBoardId(null); setMsg(null); };

  const mismatch = boat?.mesh_src_id != null && boardId != null && boardId !== boat.mesh_src_id;
  return (
    <section className="card pad stack" aria-labelledby="usb-h">
      <div className="row between">
        <h2 id="usb-h">Board on USB</h2>
        {port ? <Chip tone="ok">{port.label}</Chip> : <Chip tone="mute">Not connected</Chip>}
      </div>
      {!port ? (
        <>
          <p className="muted">Plug the board into this laptop with a USB cable. Chrome or Edge on a laptop can talk to it; phones can&apos;t.</p>
          <div className="row">
            <button className="btn primary" type="button" disabled={!supported || !!busy} onClick={() => connect(false)}>Connect board</button>
            {demo ? <button className="btn" type="button" disabled={!!busy} onClick={() => connect(true)}>Use a simulated board</button> : null}
          </div>
          {!supported ? <p className="notice">This browser can&apos;t open USB ports. Use Chrome or Edge on a laptop, or the backup script <span className="mono">firmware/tools/provision_boat.py</span>.</p> : null}
        </>
      ) : (
        <>
          <dl className="facts">
            <div><dt>Mesh id on the board</dt><dd className="mono">{boardId != null ? meshId(boardId) : '—'}</dd></div>
            <div><dt>Firmware</dt><dd>{status?.supported ? status.fw ?? '—' : 'older than STATUS?'}</dd></div>
            {status?.supported ? <>
              <div><dt>Secret on the board</dt><dd>{status.provisioned ? 'set' : 'not set'}</dd></div>
              <div><dt>GPS</dt><dd>{status.fix ? `fix, ${status.sats ?? '?'} satellites` : `no fix${status.sats != null ? `, ${status.sats} satellites` : ''}`}</dd></div>
              <div><dt>Battery</dt><dd>{status.battery != null ? `${status.battery} %` : '—'}</dd></div>
              <div><dt>Link</dt><dd>{status.link ?? '—'}</dd></div>
              <div><dt>Journey</dt><dd>{status.journey == null ? '—' : status.journey ? 'on' : 'off'}</dd></div>
            </> : null}
          </dl>
          {mismatch ? <p className="notice">The board says mesh id {boardId}, but land has {boat?.mesh_src_id} for {boat?.name}. Provision it again so both match.</p> : null}
          {status && !status.supported ? <p className="notice">This firmware has no STATUS? command, so only its mesh id can be read. Flash the latest firmware to see GPS, battery and link here.</p> : null}
          <div className="row">
            <button className="btn" type="button" disabled={!!busy} onClick={() => run('Reading…', () => read(port))}>Read again</button>
            {mode === 'both' && boat ? (
              <button className="btn primary" type="button" disabled={!!busy} onClick={provision}>
                {boat.has_secret ? 'Provision again' : 'Provision'} {boat.name}
              </button>
            ) : null}
            <button className="btn" type="button" disabled={!!busy} onClick={disconnect}>Disconnect</button>
          </div>
          {mode === 'both' && boat?.has_secret ? <p className="muted small">Provisioning again makes a new secret for land and the board together. The old secret stops working.</p> : null}
        </>
      )}
      {busy ? <p role="status" className="muted">{busy}</p> : null}
      {msg ? <p role={msg.tone === 'bad' ? 'alert' : 'status'} className={msg.tone === 'bad' ? 'banner error' : 'notice'}>{msg.text}</p> : null}
    </section>
  );
}

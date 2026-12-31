// Talking to a BoatNode over USB (the same commands provision_boat.py uses):
//   ID?                      -> "ID <mesh id>"
//   STATUS?                  -> "STATUS id=.. fw=.. provisioned=.. fix=.. sats=.. bat=.. link=.. journey=.."
//   PROVISION <id> <32 hex>  -> "OK" (then the board restarts) or "ERR ..."
// The transport is separate so the exchange can be tested without a board.

export interface LineTransport {
  writeLine(line: string): Promise<void>;
  /** Next line from the board, or null after timeoutMs. */
  readLine(timeoutMs: number): Promise<string | null>;
  close(): Promise<void>;
}

export interface BoardStatus {
  id: number | null;
  fw: string | null;
  provisioned: boolean | null;
  fix: boolean | null;
  sats: number | null;
  battery: number | null;
  link: string | null;          // InRange | Relayed | Alone | SOS | SOS-ACK
  journey: boolean | null;
  supported: boolean;           // false: firmware older than STATUS?
}

async function ask(t: LineTransport, line: string, expect: string, timeoutMs = 5000): Promise<string | null> {
  await t.writeLine(line);
  const end = Date.now() + timeoutMs;
  while (Date.now() < end) {
    const got = await t.readLine(Math.max(1, end - Date.now()));
    if (got == null) return null;
    const s = got.trim();
    if (s.startsWith(expect) || s.startsWith('ERR')) return s;   // other lines are the board's own log
  }
  return null;
}

export async function readId(t: LineTransport): Promise<number | null> {
  const r = await ask(t, 'ID?', 'ID ');
  const m = r?.match(/^ID (\d+)/);
  return m ? Number(m[1]) : null;
}

export function parseStatus(line: string): BoardStatus {
  const kv = Object.fromEntries(line.replace(/^STATUS\s*/, '').split(/\s+/).filter(Boolean)
    .map((p) => { const i = p.indexOf('='); return i < 0 ? [p, ''] : [p.slice(0, i), p.slice(i + 1)]; }));
  const n = (k: string) => (kv[k] !== undefined && /^-?\d+$/.test(kv[k]) ? Number(kv[k]) : null);
  const b = (k: string) => (kv[k] === '1' ? true : kv[k] === '0' ? false : null);
  return { id: n('id'), fw: kv.fw ?? null, provisioned: b('provisioned'), fix: b('fix'), sats: n('sats'),
           battery: n('bat'), link: kv.link ?? null, journey: b('journey'), supported: true };
}

export async function readStatus(t: LineTransport): Promise<BoardStatus | null> {
  const r = await ask(t, 'STATUS?', 'STATUS');
  if (r == null) return null;
  if (r.startsWith('ERR')) {
    return { id: null, fw: null, provisioned: null, fix: null, sats: null, battery: null, link: null, journey: null, supported: false };
  }
  return parseStatus(r);
}

export async function writeProvision(t: LineTransport, src: number, secretHex: string): Promise<'ok' | string> {
  if (!Number.isInteger(src) || src < 1 || src > 0xffef) throw new Error('mesh id must be 1..65519');
  if (!/^[0-9a-f]{32}$/i.test(secretHex)) throw new Error('secret must be 32 hex characters');
  const r = await ask(t, `PROVISION ${src} ${secretHex}`, 'OK');
  if (r === 'OK') return 'ok';
  return r ?? 'no answer';
}

/** 16 random bytes as hex, made in the browser (never shown, never logged). */
export function newSecretHex(rand: (a: Uint8Array) => Uint8Array = (a) => crypto.getRandomValues(a)): string {
  return Array.from(rand(new Uint8Array(16)), (x) => x.toString(16).padStart(2, '0')).join('');
}

// ---------------------------------------------------------------------------
// Web Serial (Chrome / Edge on a laptop)
// ---------------------------------------------------------------------------

interface SerialPortLike {
  open(o: { baudRate: number }): Promise<void>;
  close(): Promise<void>;
  readable: ReadableStream<Uint8Array> | null;
  writable: WritableStream<Uint8Array> | null;
  getInfo?(): { usbVendorId?: number; usbProductId?: number };
}

export function webSerialSupported(): boolean {
  return typeof navigator !== 'undefined' && 'serial' in navigator;
}

/** Asks the browser for a port (needs a click), opens it at 115200, waits for the ESP32 to boot. */
export async function openWebSerial(bootWaitMs = 2000): Promise<LineTransport & { label: string }> {
  const serial = (navigator as unknown as { serial: { requestPort(): Promise<SerialPortLike> } }).serial;
  const port = await serial.requestPort();
  await port.open({ baudRate: 115200 });
  const info = port.getInfo?.() ?? {};
  const label = info.usbVendorId ? `USB ${info.usbVendorId.toString(16)}:${(info.usbProductId ?? 0).toString(16)}` : 'USB serial';
  const reader = port.readable!.getReader();
  const writer = port.writable!.getWriter();
  const dec = new TextDecoder();
  let buf = '';
  let pending: Promise<ReadableStreamReadResult<Uint8Array>> | null = null;
  await new Promise((r) => setTimeout(r, bootWaitMs));       // opening the port may reset the board

  const t: LineTransport & { label: string } = {
    label,
    async writeLine(line) { await writer.write(new TextEncoder().encode(line + '\n')); },
    async readLine(timeoutMs) {
      const end = Date.now() + timeoutMs;
      for (;;) {
        const nl = buf.indexOf('\n');
        if (nl >= 0) { const line = buf.slice(0, nl).replace(/\r$/, ''); buf = buf.slice(nl + 1); return line; }
        const left = end - Date.now();
        if (left <= 0) return null;
        pending ??= reader.read();
        const r = await Promise.race([pending, new Promise<null>((res) => setTimeout(() => res(null), left))]);
        if (r == null) return null;
        pending = null;
        if (r.done) return null;
        buf += dec.decode(r.value, { stream: true });
      }
    },
    async close() {
      try { await reader.cancel(); } catch { /* already closed */ }
      reader.releaseLock(); writer.releaseLock();
      await port.close();
    },
  };
  return t;
}

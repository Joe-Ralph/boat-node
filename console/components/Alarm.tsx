'use client';
// New-SOS alarm: a repeating tone and a browser notification while the console is open,
// until someone silences it or opens the SOS page.
import { createContext, useCallback, useContext, useEffect, useRef, useState } from 'react';
import { useData, useSos } from '@/lib/data/context.tsx';
import type { SosEvent } from '@/lib/types.ts';

interface AlarmCtx {
  sounding: SosEvent | null;
  silence: () => void;
  test: () => void;
  notifications: NotificationPermission | 'unsupported';
  askNotifications: () => void;
  active: SosEvent[];
}
const Ctx = createContext<AlarmCtx | null>(null);
export const useAlarm = () => useContext(Ctx)!;

const SEEN_KEY = 'boatnode.sos.seen';

function beepLoop(ctx: AudioContext): () => void {
  let stopped = false;
  const play = () => {
    if (stopped) return;
    const t = ctx.currentTime;
    for (let i = 0; i < 3; i++) {
      const o = ctx.createOscillator(); const g = ctx.createGain();
      o.type = 'square'; o.frequency.value = i % 2 ? 660 : 880;
      g.gain.setValueAtTime(0.0001, t + i * 0.35); g.gain.exponentialRampToValueAtTime(0.25, t + i * 0.35 + 0.02);
      g.gain.exponentialRampToValueAtTime(0.0001, t + i * 0.35 + 0.3);
      o.connect(g).connect(ctx.destination); o.start(t + i * 0.35); o.stop(t + i * 0.35 + 0.32);
    }
    setTimeout(play, 2500);
  };
  play();
  return () => { stopped = true; };
}

export function AlarmProvider({ children }: { children: React.ReactNode }) {
  const { settings } = useData();
  const { data: feed } = useSos(50);
  const active = (feed ?? []).filter((e) => e.status === 'active');
  const [sounding, setSounding] = useState<SosEvent | null>(null);
  const [perm, setPerm] = useState<AlarmCtx['notifications']>('unsupported');
  const audio = useRef<AudioContext | null>(null);
  const stopTone = useRef<(() => void) | null>(null);

  useEffect(() => {
     
    setPerm(typeof Notification === 'undefined' ? 'unsupported' : Notification.permission);
    // Browsers only start audio after a click somewhere on the page.
    const unlock = () => { audio.current ??= new AudioContext(); void audio.current.resume(); };
    window.addEventListener('pointerdown', unlock, { once: true });
    return () => window.removeEventListener('pointerdown', unlock);
  }, []);

  const startTone = useCallback(() => {
    if (!settings.console_sos_sound || stopTone.current) return;
    try {
      audio.current ??= new AudioContext();
      void audio.current.resume();
      stopTone.current = beepLoop(audio.current);
    } catch { /* no audio on this device */ }
  }, [settings.console_sos_sound]);

  const silence = useCallback(() => {
    stopTone.current?.(); stopTone.current = null;
    if (sounding) {
      const seen = new Set(JSON.parse(localStorage.getItem(SEEN_KEY) ?? '[]') as string[]);
      seen.add(sounding.event_key);
      localStorage.setItem(SEEN_KEY, JSON.stringify([...seen].slice(-200)));
    }
    setSounding(null);
  }, [sounding]);

  const activeKeys = active.map((e) => e.event_key).join(',');
  useEffect(() => {
    if (!activeKeys) return;
    const seen = new Set(JSON.parse(localStorage.getItem(SEEN_KEY) ?? '[]') as string[]);
    const fresh = active.find((e) => !seen.has(e.event_key));
    if (!fresh || sounding?.event_key === fresh.event_key) return;
     
    setSounding(fresh);
    startTone();
    if (typeof Notification !== 'undefined' && Notification.permission === 'granted') {
      const n = new Notification(`SOS · ${fresh.boat_name ?? 'unknown boat'}`, { body: 'Open the BoatNode console', tag: fresh.event_key, requireInteraction: true });
      n.onclick = () => { window.focus(); location.href = '/sos'; };
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [activeKeys]);

  useEffect(() => () => { stopTone.current?.(); }, []);

  const value: AlarmCtx = {
    sounding, silence, active,
    test: () => { startTone(); setTimeout(() => { stopTone.current?.(); stopTone.current = null; }, 3000); },
    notifications: perm,
    askNotifications: () => { if (typeof Notification !== 'undefined') void Notification.requestPermission().then(setPerm); },
  };
  return <Ctx.Provider value={value}>{children}</Ctx.Provider>;
}

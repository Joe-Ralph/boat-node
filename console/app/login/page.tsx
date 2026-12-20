'use client';
import Link from 'next/link';
import { useState } from 'react';
import { createBrowserClient } from '@supabase/ssr';
import { isDemo } from '@/lib/env.ts';

export default function Login() {
  const [email, setEmail] = useState('');
  const [password, setPassword] = useState('');
  const [msg, setMsg] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const demo = isDemo();

  const sb = () => createBrowserClient(process.env.NEXT_PUBLIC_SUPABASE_URL!, process.env.NEXT_PUBLIC_SUPABASE_ANON_KEY!);
  const signIn = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true); setMsg(null);
    const { error } = await sb().auth.signInWithPassword({ email, password });
    setBusy(false);
    if (error) setMsg(error.message); else location.href = '/';
  };
  const magic = async () => {
    setBusy(true); setMsg(null);
    const { error } = await sb().auth.signInWithOtp({ email, options: { emailRedirectTo: `${location.origin}/auth/callback`, shouldCreateUser: false } });
    setBusy(false);
    setMsg(error ? error.message : 'Check your email for the sign-in link.');
  };

  return (
    <main style={{ minHeight: '100vh', display: 'grid', placeItems: 'center', padding: 16, background: '#0F2235' }}>
      <form onSubmit={signIn} className="card pad stack" style={{ width: 'min(400px, 100%)' }}>
        <div><h1 style={{ fontSize: 24 }}>BoatNode console</h1><p className="muted">Neduvaai · admins only</p></div>
        {demo ? <div className="banner demo">Demo mode: no sign-in needed. <Link href="/">Open the console</Link></div> : null}
        <label className="field">Email<input type="email" autoComplete="username" required value={email} onChange={(e) => setEmail(e.target.value)} /></label>
        <label className="field">Password<input type="password" autoComplete="current-password" value={password} onChange={(e) => setPassword(e.target.value)} /></label>
        {msg ? <p role="alert" className="notice">{msg}</p> : null}
        <button className="btn primary" type="submit" disabled={busy || demo || !password}>Sign in</button>
        <button className="btn" type="button" disabled={busy || demo || !email} onClick={magic}>Email me a sign-in link</button>
      </form>
    </main>
  );
}

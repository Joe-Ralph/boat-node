'use client';
import Link from 'next/link';
import { Suspense, useState } from 'react';
import { useSearchParams } from 'next/navigation';
import { useFleet } from '@/lib/data/context.tsx';
import { meshId } from '@/lib/frames.ts';
import BoatForm from '@/components/BoatForm.tsx';
import UsbPanel from '@/components/UsbPanel.tsx';
import { PageHead } from '@/components/ui.tsx';

function NewBoat() {
  const params = useSearchParams();
  const src = Number(params.get('src')) || null;
  const fleet = useFleet();
  const [id, setId] = useState<string | null>(null);
  const saved = id ? fleet.data?.find((b) => b.id === id) ?? null : null;
  // An unregistered board keeps the mesh id it already sends with.
  const boat = saved && src && saved.mesh_src_id == null ? { ...saved, mesh_src_id: src } : saved;

  return (
    <>
      <PageHead title="Add a boat" sub={src ? `Registering the board land hears as ${meshId(src)}` : 'Two steps: the boat\'s details, then give its board a mesh id and secret over USB.'} />
      <ol className="row" style={{ listStyle: 'none', padding: 0, margin: 0, gap: 8 }} aria-label="Steps">
        <li className={`chip ${id ? 'ok' : 'warn'}`}>1. Details{id ? ' saved' : ''}</li>
        <li className={`chip ${saved?.has_secret ? 'ok' : 'mute'}`}>2. Provision the board</li>
      </ol>
      {!id ? <BoatForm boat={null} submitLabel="Save and continue" onSaved={setId} /> : (
        <>
          <p className="notice">Saved {saved?.name ?? 'the boat'}. Now connect its board to give it a mesh id and secret{src ? ` (it keeps ${src})` : ', the next free one'}.</p>
          <UsbPanel boat={boat} />
          <div className="row">
            <Link className="btn" href={`/boats/${id}`}>Open the boat</Link>
            <span className="muted small">No USB here? Run <span className="mono">firmware/tools/provision_boat.py</span> later; the boat waits as Not provisioned.</span>
          </div>
        </>
      )}
    </>
  );
}

export default function Page() {
  return <Suspense fallback={null}><NewBoat /></Suspense>;
}

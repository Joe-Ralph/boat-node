import Shell from '@/components/Shell.tsx';
import { DataProvider } from '@/lib/data/context.tsx';
import { isDemo } from '@/lib/env.ts';
export const dynamic = 'force-dynamic';

export default function ConsoleLayout({ children }: { children: React.ReactNode }) {
  return (
    <DataProvider demo={isDemo()}>
      <Shell>{children}</Shell>
    </DataProvider>
  );
}

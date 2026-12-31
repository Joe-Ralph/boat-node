// Demo mode: NEXT_PUBLIC_BOATNODE_DEMO=1, or no Supabase settings at all.
export const isDemo = () =>
  process.env.NEXT_PUBLIC_BOATNODE_DEMO === '1' ||
  !process.env.NEXT_PUBLIC_SUPABASE_URL || !process.env.NEXT_PUBLIC_SUPABASE_ANON_KEY;

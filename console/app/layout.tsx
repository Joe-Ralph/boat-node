import type { Metadata, Viewport } from 'next';
import './globals.css';

export const metadata: Metadata = {
  title: 'BoatNode console · Neduvaai',
  description: 'Boats, gateways, live frames and SOS for the BoatNode mesh',
};
export const viewport: Viewport = { width: 'device-width', initialScale: 1, themeColor: '#0F2235' };

export default function RootLayout({ children }: { children: React.ReactNode }) {
  return (
    <html lang="en">
      <body>{children}</body>
    </html>
  );
}

'use client';
import 'leaflet/dist/leaflet.css';
import L from 'leaflet';
import { CircleMarker, MapContainer, Marker, Polyline, TileLayer, Tooltip, useMap } from 'react-leaflet';
import { useEffect } from 'react';
import type { MapBoat, MapGateway, MapTrail } from './FleetMap.tsx';

const gwIcon = (up: boolean) => L.divIcon({
  className: '',
  html: `<div style="width:18px;height:18px;border-radius:4px;background:${up ? '#0F2235' : '#8A97A6'};border:2px solid #fff;box-shadow:0 1px 3px rgba(0,0,0,.4)"></div>`,
  iconSize: [18, 18], iconAnchor: [9, 9],
});

function Fit({ points, key2 }: { points: [number, number][]; key2: string }) {
  const map = useMap();
  useEffect(() => {
    if (points.length === 1) map.setView(points[0], 13);
    else if (points.length > 1) map.fitBounds(L.latLngBounds(points), { padding: [30, 30], maxZoom: 13 });
    // fit once per set of things shown
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [key2]);
  return null;
}

export default function FleetMapInner({ boats, gateways, trails, onPick, showLinks = true, labels = false }: {
  boats: MapBoat[]; gateways: MapGateway[]; trails?: MapTrail[]; onPick?: (id: string) => void; showLinks?: boolean; labels?: boolean;
}) {
  const pts: [number, number][] = [...boats.map((b) => [b.lat, b.lon] as [number, number]), ...gateways.map((g) => [g.lat, g.lon] as [number, number])];
  const bySrc = new Map(boats.filter((b) => b.src != null).map((b) => [b.src!, b]));
  const fitKey = `${boats.length}:${gateways.length}`;
  return (
    <MapContainer center={[8.05, 77.53]} zoom={12} style={{ height: '100%', width: '100%' }} scrollWheelZoom>
      <TileLayer attribution='&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors'
                 url="https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png" />
      <Fit points={pts} key2={fitKey} />
      {trails?.map((t) => (
        <Polyline key={`t-${t.id}`} positions={t.points} pathOptions={{ color: t.color, weight: 2, opacity: 0.6 }} />
      ))}
      {showLinks && boats.filter((b) => b.viaSrc != null && bySrc.has(b.viaSrc)).map((b) => {
        const c = bySrc.get(b.viaSrc!)!;
        return <Polyline key={`l-${b.id}`} positions={[[b.lat, b.lon], [c.lat, c.lon]]} pathOptions={{ color: '#0B5CAD', weight: 2, dashArray: '6 5' }} />;
      })}
      {gateways.map((g) => (
        <Marker key={g.id} position={[g.lat, g.lon]} icon={gwIcon(g.up)}>
          <Tooltip direction="top">{g.name} · {g.up ? 'up' : 'down'}</Tooltip>
        </Marker>
      ))}
      {boats.map((b) => (
        <CircleMarker key={b.id} center={[b.lat, b.lon]} radius={b.sos ? 11 : 8}
                      pathOptions={{ color: '#fff', weight: b.sos ? 3 : 2, fillColor: b.color, fillOpacity: 1 }}
                      eventHandlers={onPick ? { click: () => onPick(b.id) } : undefined}>
          <Tooltip direction="top" permanent={labels || b.sos}>{b.sos ? `SOS · ${b.name}` : b.name}{b.note ? ` · ${b.note}` : ''}</Tooltip>
        </CircleMarker>
      ))}
    </MapContainer>
  );
}

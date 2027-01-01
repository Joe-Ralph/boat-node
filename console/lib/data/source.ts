import type {
  Admin, BoatFields, FleetBoat, FrameQuery, Gateway, GatewayFields, GatewayKey, LogPoint, Me, MeshFrame, Person, Settings,
  SosEvent, Topic, UnknownSource, Village,
} from '../types.ts';

/** Everything the console reads or changes. Supabase in production, a simulated fleet in demo mode. */
export interface Source {
  readonly kind: 'supabase' | 'demo';
  whoami(): Promise<Me>;
  fleet(): Promise<FleetBoat[]>;
  gateways(): Promise<Gateway[]>;
  frames(q: FrameQuery): Promise<MeshFrame[]>;
  unknownSources(hours: number, village?: string | null): Promise<UnknownSource[]>;
  sosFeed(limit: number): Promise<SosEvent[]>;
  setSosAck(eventKey: string, ack: 1 | 2 | 3): Promise<void>;
  villages(): Promise<Village[]>;
  people(): Promise<Person[]>;
  admins(): Promise<Admin[]>;
  /** Also moves an admin to another village. The person has to have signed up already. */
  appointAdmin(email: string, villageId: string): Promise<void>;
  removeAdmin(id: string): Promise<void>;
  settings(): Promise<Settings>;
  saveSettings(s: Partial<Settings>): Promise<void>;
  saveBoat(id: string | null, f: BoatFields): Promise<string>;
  nextMeshSrc(): Promise<number>;
  provisionBoat(id: string, src: number | null, secretHex: string): Promise<number>;
  unpairBoat(id: string): Promise<void>;
  saveGateway(id: string, f: GatewayFields): Promise<void>;
  /** Fails if a gateway with this id is there already. */
  addGateway(id: string, f: GatewayFields): Promise<void>;
  gatewayKeys(): Promise<GatewayKey[]>;
  /** Takes the key's SHA-256 and last four characters. Older keys end when the Pi first uses this one. */
  addGatewayKey(id: string, keyHash: string, hint: string): Promise<void>;
  /** The Pi is turned away from now on, whatever key it has. */
  cancelGatewayKeys(id: string): Promise<void>;
  boatLogs(ids: string[] | null, from: Date, to: Date): Promise<LogPoint[]>;
  /** Calls back when something changed; returns an unsubscribe. */
  subscribe(cb: (t: Topic) => void): () => void;
  signOut(): Promise<void>;
  /** Demo only: the same data synchronously, so pages render complete on the server. */
  snapshot?(key: string): unknown;
}

/** Turns Postgres errors from the console functions into plain words. */
export function friendlyError(e: unknown): string {
  const msg = e instanceof Error ? e.message : typeof e === 'object' && e && 'message' in e ? String((e as { message: unknown }).message) : String(e);
  const map: Record<string, string> = {
    not_an_admin: 'This account is not a console admin.',
    super_admin_only: 'Only a super admin can change this.',
    not_your_village: 'That boat belongs to another village.',
    name_required: 'The boat needs a name.',
    mesh_src_in_use: 'Another boat already has that mesh id.',
    mesh_src_out_of_range: 'Mesh ids run from 1 to 65519.',
    secret_must_be_32_hex_chars: 'The secret must be 32 hex characters.',
    boat_not_found: 'That boat no longer exists.',
    bad_gateway_id: 'Gateway ids use letters, digits, dots, dashes and underscores.',
    gateway_exists: 'A gateway with that id is there already.',
    gateway_not_found: 'That gateway no longer exists.',
    gateway_number_in_use: 'Another gateway has that number.',
    bad_gateway_number: 'Gateway numbers run from 0xFFF0 to 0xFFFE.',
    no_such_person: 'Nobody has signed up with that address, or they are no longer a village admin.',
    pick_a_village: 'Pick a village.',
    is_super_admin: 'That account is a super admin already.',
    'Could not find the function': 'The database is missing a newer schema (backend/migrations).',
    range_too_long: 'Pick 31 days or less.',
  };
  for (const [k, v] of Object.entries(map)) if (msg.includes(k)) return v;
  if (msg.includes('bad_value')) return 'That value is out of range.';
  return msg;
}

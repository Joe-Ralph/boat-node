// The village picker: a super admin looks at one village at a time, or at all of them.
// Village admins have no picker; the database only gives them their own.

/** null: every village. 'none': what has no village set. Else a village's id. */
export type VillagePick = string | null;
export const NO_VILLAGE = 'none';

export const inVillage = (pick: VillagePick, id: string | null | undefined): boolean =>
  pick == null || (pick === NO_VILLAGE ? id == null : id === pick);

// Suggested cutting values. Deliberately cautious starting points, always editable.

import type { Kind } from "./plan";

export type ToolKind = "hss" | "carbide";
export type Material = "steel" | "stainless" | "iron" | "aluminium" | "brass" | "pom";

interface Row { name: string; hss: number; carbide: number; doc: number; feed: number; finish: number } // m/min, mm
export const MATERIALS: Record<Material, Row> = {
  steel: { name: "Mild steel", hss: 25, carbide: 100, doc: 1, feed: 0.2, finish: 0.08 },
  stainless: { name: "Stainless steel", hss: 15, carbide: 70, doc: 0.7, feed: 0.15, finish: 0.08 },
  iron: { name: "Cast iron", hss: 18, carbide: 70, doc: 1, feed: 0.2, finish: 0.1 },
  aluminium: { name: "Aluminium", hss: 75, carbide: 200, doc: 1.5, feed: 0.2, finish: 0.08 },
  brass: { name: "Brass", hss: 60, carbide: 150, doc: 1, feed: 0.15, finish: 0.08 },
  pom: { name: "Plastic (POM)", hss: 100, carbide: 200, doc: 1.5, feed: 0.2, finish: 0.1 },
};

export interface Values { rpm: number; feed: number; finish: number; doc: number }
export interface Limits { maxRpm: number; zAccel: number; zMax: number }

const RUN_IN = 6; // mm that a thread may need to catch up with the spindle

/** Rounded down to two digits, as nobody sets a lathe to 1273 rpm. */
export function roundRpm(v: number): number {
  const step = 10 ** Math.max(0, Math.floor(Math.log10(Math.max(v, 1))) - 1);
  return Math.max(1, Math.floor(v / step + 1e-9) * step);
}

export function suggest(kind: Kind, material: Material, tool: ToolKind, diameter: number, m: Limits, lead = 0): Values {
  const row = MATERIALS[material];
  const slow = kind === "groove" || kind === "part" ? 0.5 : kind === "thread" ? 1 / 3 : 1;
  let rpm = (1000 * row[tool] * slow) / (Math.PI * Math.max(diameter, 1));
  if (kind === "thread" && lead > 0) {
    // Leaves the 10% by which the spindle may turn faster
    const v = Math.min(Math.sqrt((RUN_IN * m.zAccel) / 3), 0.85 * m.zMax);
    rpm = Math.min(rpm, (v / lead) * 60 / 1.1);
  }
  const plunge = kind === "groove" || kind === "part";
  return {
    rpm: roundRpm(Math.min(rpm, m.maxRpm)),
    feed: plunge ? 0.05 : row.feed, finish: plunge ? 0.05 : row.finish, doc: row.doc,
  };
}

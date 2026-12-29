// Thread sizes, depths and pass schedules.

import { IN } from "./units";

export type Series = "metric" | "imperial";
export type Grade = "coarse" | "fine";
export type Form = "external" | "internal";
export interface Size { label: string; pitch: number; tpi?: number } // pitch in mm

const metric = (...list: [string, number][]): Size[] => list.map(([label, pitch]) => ({ label, pitch }));
const inch = (...list: [string, number][]): Size[] => list.map(([label, tpi]) => ({ label: `${label}-${tpi}`, tpi, pitch: IN / tpi }));

export const SIZES: Record<Series, Record<Grade, Size[]>> = {
  metric: {
    coarse: metric(["M3", 0.5], ["M4", 0.7], ["M5", 0.8], ["M6", 1], ["M8", 1.25], ["M10", 1.5], ["M12", 1.75],
      ["M14", 2], ["M16", 2], ["M18", 2.5], ["M20", 2.5], ["M24", 3], ["M30", 3.5], ["M36", 4]),
    fine: metric(["M8", 1], ["M10", 1.25], ["M12", 1.25], ["M12", 1.5], ["M14", 1.5], ["M16", 1.5], ["M20", 1.5],
      ["M24", 2], ["M30", 2]),
  },
  imperial: {
    coarse: inch(["1/4", 20], ["5/16", 18], ["3/8", 16], ["7/16", 14], ["1/2", 13], ["9/16", 12], ["5/8", 11],
      ["3/4", 10], ["7/8", 9], ["1", 8]),
    fine: inch(["1/4", 28], ["5/16", 24], ["3/8", 24], ["7/16", 20], ["1/2", 20], ["9/16", 18], ["5/8", 18],
      ["3/4", 16], ["7/8", 14], ["1", 12]),
  },
};

/** The controller reports three decimals. */
export const samePitch = (a: number, b: number) => Math.abs(a - b) < 0.0011;

export const pitchText = (pitch: number, series: Series) =>
  series === "imperial" ? `${Number((IN / pitch).toFixed(1))} TPI` : `${Number(pitch.toFixed(3))} mm`;

export const threadDepth = (pitch: number, form: Form) => (form === "internal" ? 0.5413 : 0.6134) * pitch;

export function suggestPasses(depth: number): number {
  const steps = [0.3, 0.6, 1, 1.5, 2];
  const i = steps.findIndex((d) => depth <= d);
  return i < 0 ? 8 : i + 3;
}

export interface Pass {
  n: number;
  cut: number; // radial, mm
  depth: number; // radial, from the surface
  compound: number; // the same depth on a compound slide set over
  spring: boolean;
}

/** Equal chip area in every pass, then spring passes at full depth. */
export function schedule(depth: number, cuts: number, springs: number, compoundDeg: number): Pass[] {
  const along = 1 / Math.cos((compoundDeg * Math.PI) / 180);
  const at = (n: number) => depth * Math.sqrt(n / cuts);
  return Array.from({ length: cuts + springs }, (_, i) => {
    const n = i + 1;
    const spring = n > cuts;
    const deep = spring ? depth : at(n);
    return { n, cut: spring ? 0 : deep - at(n - 1), depth: deep, compound: deep * along, spring };
  });
}

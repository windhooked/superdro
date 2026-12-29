// Which number of an operation belongs to which edge of the drawing. No drawing here.

import type { Operation } from "./plan";

/**
 * A dimension, in mm. "x": between two radii, taken from the workpiece at Z `at`.
 * "z": between two places along the axis, taken from the workpiece at radius `at`.
 * "slope": a line from [x, z] to [x, z].
 */
export type Dim = { key: string; quiet?: boolean } & (
  | { along: "x" | "z"; from: number; to: number; at: number }
  | { along: "slope"; from: [number, number]; to: [number, number] });

/** All dimensions of an operation. Quiet ones only show while their number is being entered. */
export function dims(o: Operation): Dim[] {
  const r0 = o.d0 / 2;
  const x = (key: string, from: number, to: number, at: number, quiet = false): Dim => ({ key, along: "x", from, to, at, quiet });
  const z = (key: string, from: number, to: number, at: number, quiet = false): Dim => ({ key, along: "z", from, to, at, quiet });
  const clear = z("clear", 0, o.clear, r0, true);
  switch (o.kind) {
    case "turn": return [x("d1", 0, o.d1 / 2, 0), x("d0", 0, r0, 0), z("len", -o.len, 0, r0),
      x("doc", r0 - o.doc, r0, 0, true), x("allow", o.d1 / 2, o.d1 / 2 + o.allow, 0, true), z("chamfer", -o.chamfer, 0, o.d1 / 2, true), clear];
    case "face": return [x("d0", 0, r0, 0), z("amount", -o.amount, 0, r0), x("inner", 0, o.inner / 2, -o.amount, o.inner <= 0),
      z("doc", -o.doc, 0, r0, true), z("allow", -o.amount, o.allow - o.amount, r0, true), clear];
    case "thread": return [x("d0", 0, r0, 0), z("len", -o.len, 0, r0), x("depth", r0 - o.depth, r0, 0), clear];
    case "taper": return [x("small", 0, o.small / 2, 0), x("large", 0, o.large / 2, -o.len, Math.abs(o.large - o.d0) < 1e-6), x("d0", 0, r0, 0),
      z("len", -o.len, 0, r0), { key: "angle", along: "slope", from: [o.small / 2, 0], to: [o.large / 2, -o.len] },
      x("doc", r0 - o.doc, r0, 0, true), x("allow", o.small / 2, o.small / 2 + o.allow, 0, true), clear];
    case "chamfer": {
      const deep = o.size * Math.tan((o.angle * Math.PI) / 180);
      return [x("d0", 0, r0, o.at), z("size", o.at - o.size, o.at, r0), { key: "angle", along: "slope", from: [r0 - deep, o.at], to: [r0, o.at - o.size] },
        z("at", o.at, 0, r0, Math.abs(o.at) < 1e-6), z("doc", o.at - o.doc, o.at, r0, true), z("clear", o.at, o.at + o.clear, r0, true)];
    }
    case "groove": return [x("d1", 0, o.d1 / 2, o.at), x("d0", 0, r0, 0), z("width", o.at - o.width, o.at, r0), z("at", o.at, 0, r0),
      z("tip", o.at - o.tip, o.at, o.d1 / 2, true), x("peck", r0 - o.peck, r0, o.at, true), x("clear", r0, r0 + o.clear, o.at, true)];
    case "part": return [x("d0", 0, r0, 0), z("at", o.at, 0, r0), z("tip", o.at - o.tip, o.at, r0), x("d1", 0, o.d1 / 2, o.at, o.d1 <= 0),
      x("slowBelow", 0, o.slowBelow / 2, o.at, true), x("peck", r0 - o.peck, r0, o.at, true), x("clear", r0, r0 + o.clear, o.at, true)];
  }
}

/** Moves labels apart that would be on top of each other. The order stays. */
export function spread(at: number[], gap: number, max: number): number[] {
  const order = at.map((_, i) => i).sort((a, b) => at[a] - at[b] || a - b);
  const out = [...at];
  order.forEach((i, n) => { if (n) out[i] = Math.max(out[i], out[order[n - 1]] + gap); });
  for (let n = order.length - 1, most = max; n >= 0; n--, most -= gap) out[order[n]] = Math.min(out[order[n]], most);
  return out;
}

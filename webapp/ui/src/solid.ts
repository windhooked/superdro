// The finished part as a body of revolution with a quarter cut out, seen from the free end and
// slightly from above. Geometry only: Z along the axis, Y up, W toward the operator, in mm.
//
// Nothing can be in front of the two faces of the cut, because the viewer looks in through the
// missing quarter. So they are drawn last, flat, with the passes and the dimensions on them.

import type { Operation } from "./plan";

const YAW = (30 * Math.PI) / 180, PITCH = (24 * Math.PI) / 180;
const ca = Math.cos(YAW), sa = Math.sin(YAW), cb = Math.cos(PITCH), sb = Math.sin(PITCH);

/** From the part to the picture, in mm: right and down. */
export const project = (z: number, y: number, w: number): [number, number] => [z * ca - w * sa, (z * sa + w * ca) * sb - y * cb];
/** Toward the viewer, as [z, y, w]. */
export const VIEW = [sa * cb, sb, ca * cb] as const;
/** SVG matrices for the upright and the level face of the cut, from [z, radius]. */
export const UPRIGHT = [ca, sa * sb, 0, -cb] as const;
export const LEVEL = [ca, sa * sb, -sa, ca * sb] as const;

/** A piece of the part between two places on the axis: a cylinder or a cone. */
export interface Slab { z0: number; z1: number; r0: number; r1: number }

const TEETH = 90; // more would be a grey blur

/** The part as it will be, from left to right. Copes with numbers that make no sense yet. */
export function finished(o: Operation, left: number): Slab[] {
  const R = Math.max(o.d0 / 2, 0.01), list: Slab[] = [];
  const add = (from: number, to: number, r0: number, r1 = r0) => {
    const ok = (r: number) => Math.min(R, Math.max(0, Number.isFinite(r) ? r : R));
    const z0 = Math.max(from, list.length ? list[list.length - 1].z1 : left), z1 = Math.min(to, 0) + 0; // never "minus zero"
    if (!(z1 - z0 > 1e-6)) return;
    const at = (z: number) => (to - from > 1e-9 ? r0 + ((r1 - r0) * (z - from)) / (to - from) : r1);
    list.push({ z0, z1, r0: ok(at(z0)), r1: ok(at(z1)) });
  };
  switch (o.kind) {
    case "turn": {
      const r = o.d1 / 2, c = Math.max(0, o.chamfer);
      add(left, -o.len, R); add(-o.len, -c, r); add(-c, 0, r, r - c);
      break;
    }
    case "face": add(left, -o.amount, R); if (o.inner > 0) add(-o.amount, 0, o.inner / 2); break;
    case "thread": {
      add(left, -o.len, R);
      const n = o.len / o.pitch, r = R - o.depth;
      if (!(n > 0 && n <= TEETH)) { add(-o.len, 0, R); break; }
      for (let i = Math.ceil(n); i > 0; i--) {
        const z = -i * o.pitch, p = o.pitch;
        add(z, z + p * 0.45, R, r); add(z + p * 0.45, z + p * 0.55, r); add(z + p * 0.55, z + p, r, R);
      }
      break;
    }
    case "taper": add(left, -o.len, R); add(-o.len, 0, o.large / 2, o.small / 2); break;
    case "chamfer": add(left, o.at - o.size, R); add(o.at - o.size, o.at, R, R - o.size * Math.tan((o.angle * Math.PI) / 180)); break;
    case "groove": add(left, o.at - o.width, R); add(o.at - o.width, o.at, o.d1 / 2); add(o.at, 0, R); break;
    case "part": add(left, o.at - o.tip, R); add(o.at - o.tip, o.at, o.d1 / 2); add(o.at, 0, R); break;
  }
  return list;
}

/** Half of the section, as points of an SVG path in [z, radius]. */
export const section = (list: Slab[]): string => list.length
  ? `M${list[0].z0},0${list.map((s) => `L${s.z0},${s.r0}L${s.z1},${s.r1}`).join("")}L${list[list.length - 1].z1},0Z` : "";

/** How far to the left the picture goes: past the cut, not all the way to the chuck. */
export function leftEnd(o: Operation, len: number): number {
  const cut = o.kind === "face" ? -o.amount : o.kind === "chamfer" ? o.at - o.size : o.kind === "groove" ? o.at - o.width : o.kind === "part" ? o.at - o.tip : -o.len;
  const want = (Number.isFinite(cut) ? cut : 0) - Math.max(o.d0 * 0.3, 3);
  return want < -len ? Math.min(-len, (Number.isFinite(cut) ? cut : 0) - 1) : want;
}

export interface Quad { points: [number, number][]; light: number }

const bump = (x: number, at: number, wide: number) => Math.exp(-(((x - at) / wide) ** 2));

/** Brightness of a turned surface: bright and dark bands around it, as polished metal reflects a room. */
export function around(deg: number, slope = 0): number {
  const v = 0.3 + 0.34 * bump(deg, 88, 26) + 0.4 * bump(deg, 128, 11) + 0.12 * bump(deg, 190, 26) + 0.35 * bump(deg, 335, 30);
  return Math.min(1, Math.max(0, v - slope * 0.12)); // a cone toward the free end catches more light
}
/** Brightness of a faced surface: two brighter fans from the centre. */
export const faced = (deg: number) => 0.44 + 0.16 * Math.cos(((deg - 125) * Math.PI) / 90);

/** The outside of the part, in the order to paint it: the viewer is at the right, so from left to right. */
export function surface(list: Slab[], step = 5): Quad[] {
  const out: Quad[] = [];
  const at = (z: number, r: number, deg: number) => { const a = (deg * Math.PI) / 180; return project(z, r * Math.cos(a), r * Math.sin(a)); };
  list.forEach((s, i) => {
    const slope = (s.r1 - s.r0) / (s.z1 - s.z0), m = Math.hypot(1, slope);
    for (let deg = 90; deg < 360; deg += step) {
      const a = ((deg + step / 2) * Math.PI) / 180, n = [-slope / m, Math.cos(a) / m, Math.sin(a) / m];
      if (n[0] * VIEW[0] + n[1] * VIEW[1] + n[2] * VIEW[2] <= 0) continue;
      out.push({ points: [at(s.z0, s.r0, deg), at(s.z1, s.r1, deg), at(s.z1, s.r1, deg + step), at(s.z0, s.r0, deg + step)], light: around(deg + step / 2, slope) });
    }
    if (s.r1 > (list[i + 1]?.r0 ?? 0) + 1e-6) { // a face toward the free end
      for (let deg = 90; deg < 360; deg += step)
        out.push({ points: [project(s.z1, 0, 0), at(s.z1, s.r1, deg), at(s.z1, s.r1, deg + step)], light: faced(deg + step / 2) });
    }
  });
  return out;
}

/** The room the stock takes in the picture: [left, right, top, bottom]. */
export function extent(left: number, right: number, r: number): [number, number, number, number] {
  let box: [number, number, number, number] = [Infinity, -Infinity, Infinity, -Infinity];
  for (const z of [left, right]) for (let deg = 0; deg < 360; deg += 10) {
    const a = (deg * Math.PI) / 180, [x, y] = project(z, r * Math.cos(a), r * Math.sin(a));
    box = [Math.min(box[0], x), Math.max(box[1], x), Math.min(box[2], y), Math.max(box[3], y)];
  }
  return box;
}

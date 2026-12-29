// The three-jaw chuck seen from above, one column of pixels at a time: along the spindle axis
// nothing changes within a strip, so a column stretched to the strip's width is the picture.
// Angles in turns; 0 points up at the viewer, and a quarter turn later toward the operator.

const THIRD = 1 / 3; // jaws, key sockets and marks all repeat three times a turn
const TAU = 2 * Math.PI;

/** How fast the picture turns: the true speed while the eye, and 20 pictures a second, can follow. */
export const shownRpm = (rpm: number) => Math.sign(rpm) * Math.min(Math.abs(rpm), 150);

/**
 * The part of a turn that one picture smears together. Grows with the true speed until the jaws
 * are nearly an even band; what is left of them shows that the chuck still turns.
 */
export function smear(rpm: number): number {
  const v = Math.abs(rpm);
  const t = Math.min(1, Math.max(0, (v - 60) / 340));
  const seen = v / 60 / 60; // what passes in 1/60 s
  return Math.min(THIRD * 0.9, seen + (THIRD * 0.9 - seen) * t * t * (3 - 2 * t));
}

/** Brightness of a steel face pointing at (toward the operator, up); the lamp hangs behind the lathe. */
export function light(y: number, up: number): number {
  const d = Math.max(0, up * 0.947 - y * 0.32);
  return 0.17 + 0.42 * d + 0.3 * d ** 14;
}

export interface Face { from: number; to: number; light: number }

/** The two faces of a jaw that can be seen from above, as extents across the axis. */
export function jawFaces(turn: number, inner: number, outer: number, width: number): Face[] {
  const s = Math.sin(turn * TAU), c = Math.cos(turn * TAU);
  const half = width / 2, side = s > 0 ? -1 : 1;
  const face = (a: number, b: number, l: number): Face => ({ from: Math.min(a, b), to: Math.max(a, b), light: l });
  const end = (c > 0 ? outer : inner) * s;
  return [
    face(end - half * c, end + half * c, c > 0 ? light(s, c) : light(-s, -c)),
    face(inner * s + side * half * c, outer * s + side * half * c, light(side * c, Math.abs(s))),
  ];
}

/** How much of the smear a mark of the given half width covers at an angle from it, 0 to 1. */
export function covered(angle: number, half: number, smeared: number): number {
  const from = angle - Math.floor(angle / THIRD) * THIRD;
  let sum = 0;
  for (let i = 0; i < 3; i++) sum += Math.max(0, Math.min(from + smeared, i * THIRD + half) - Math.max(from, i * THIRD - half));
  return Math.min(1, sum / smeared);
}

type Rgb = readonly [number, number, number];
const DARK: Rgb = [14, 27, 27], BRIGHT: Rgb = [226, 233, 229];
const steel = (l: number, i: number) => DARK[i] + (BRIGHT[i] - DARK[i]) * l;

/** The workpiece's shading from its far to its near edge; the drawing in SVG uses the same. */
export const BAR: readonly (readonly [number, string])[] = [[0, "#59676b"], [0.34, "#dfe5e2"], [0.6, "#9caaac"], [1, "#3f4b4f"]];
const BAR_RGB = BAR.map(([at, hex]) => [at, [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16))] as const);
function bar(at: number, i: number): number {
  let n = 1;
  while (n < BAR_RGB.length - 1 && at > BAR_RGB[n][0]) n++;
  const [a, from] = BAR_RGB[n - 1], [b, to] = BAR_RGB[n];
  return from[i] + ((to[i] - from[i]) * Math.min(1, Math.max(0, at - a) / (b - a)));
}

/** Pixels, not mm. `edge` is the width of the dark line around a face. */
export interface Jaws { bar: number; outer: number; width: number; edge: number }

const N = 5; // red, green, blue, how solid, how much of it is jaw
let sum = new Float32Array(0), one = new Float32Array(0);

function paint(from: number, to: number, mid: number, jaw: number, colour: (i: number, y: number) => number) {
  const last = Math.min(one.length / N - 1, Math.ceil(to + mid) - 1);
  for (let row = Math.max(0, Math.floor(from + mid)); row <= last; row++) {
    const cover = Math.min(to + mid, row + 1) - Math.max(from + mid, row);
    if (cover <= 0) continue;
    const at = row * N;
    for (let i = 0; i < 3; i++) one[at + i] += (colour(i, row + 0.5 - mid) - one[at + i]) * cover;
    one[at + 3] += (1 - one[at + 3]) * cover;
    one[at + 4] += (jaw - one[at + 4]) * cover;
  }
}

function paintJaw(turn: number, j: Jaws, mid: number) {
  for (const f of jawFaces(turn, j.bar, j.outer, j.width)) {
    if (f.to - f.from < 0.05) continue;
    const l = f.light * 0.88, edge = Math.min(j.edge, (f.to - f.from) / 5);
    if (edge) paint(f.from, f.to, mid, 1, (i) => steel(l * 0.45, i));
    paint(f.from + edge, f.to - edge, mid, 1, (i) => steel(l, i));
  }
}

/**
 * The jaws around the workpiece: those below the axis go behind it, the others in front.
 * `out` is one column of RGBA with the axis in its middle; in `seam` only the jaws are darker.
 */
export function jawColumn(out: Uint8ClampedArray, seam: Uint8ClampedArray, j: Jaws, turn: number, smeared: number) {
  const rows = out.length / 4, mid = rows / 2;
  if (sum.length !== rows * N) { sum = new Float32Array(rows * N); one = new Float32Array(rows * N); }
  const n = Math.max(1, Math.min(36, Math.ceil(smeared * 180))); // 2 to 3 degrees apart
  sum.fill(0);
  for (let k = 0; k < n; k++) {
    const now = turn - (smeared * k) / n;
    one.fill(0);
    for (const front of [false, true]) {
      for (let i = 0; i < 3; i++) if (Math.cos((now + i * THIRD) * TAU) > 0 === front) paintJaw(now + i * THIRD, j, mid);
      if (!front) paint(-j.bar, j.bar, mid, 0, (i, y) => bar((y / j.bar + 1) / 2, i));
    }
    // Colours are weighted with how solid they are, for the mean of the pictures
    for (let at = 0; at < one.length; at += N) {
      const a = one[at + 3];
      for (let i = 0; i < 3; i++) sum[at + i] += one[at + i] * a;
      sum[at + 3] += a;
      sum[at + 4] += one[at + 4];
    }
  }
  for (let row = 0; row < rows; row++) {
    const from = row * N, to = row * 4, a = sum[from + 3], dark = 1 - (0.5 * sum[from + 4]) / n;
    for (let i = 0; i < 3; i++) {
      out[to + i] = a ? sum[from + i] / a : 0;
      seam[to + i] = out[to + i] * dark;
    }
    out[to + 3] = seam[to + 3] = (a / n) * 255;
  }
}

/** The round body, with marks of the given width at every third of a turn from `turn`. */
export function bodyColumn(out: Uint8ClampedArray, radius: number, mark?: { turn: number; width: number; light: number; smeared: number }) {
  const mid = out.length / 8;
  for (let row = 0; row < mid * 2; row++) {
    const y = row + 0.5 - mid, at = row * 4;
    const n = Math.min(1, Math.abs(y) / radius) * Math.sign(y), up = Math.sqrt(1 - n * n);
    let l = light(n, up) * 0.8;
    if (mark) {
      const pixel = 1 / (TAU * radius * Math.max(0.15, up));
      const c = covered(mark.turn - Math.asin(n) / TAU - Math.max(mark.smeared, pixel), mark.width / 2 / (TAU * radius), Math.max(mark.smeared, pixel));
      l += (l * mark.light - l) * c;
    }
    for (let i = 0; i < 3; i++) out[at + i] = steel(l, i);
    out[at + 3] = Math.min(1, Math.max(0, radius + 0.5 - Math.abs(y))) * 255;
  }
}

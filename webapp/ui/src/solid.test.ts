import { expect, test } from "bun:test";
import type { Operation } from "./plan";
import { extent, finished, leftEnd, project, section, surface, UPRIGHT } from "./solid";

const common = { rpm: 260, feed: 0.2, finish: 0.08, doc: 1, clear: 1, nose: 0.2, d0: 30 };
const op = (o: object) => ({ ...common, ...o }) as Operation;
const turn = op({ kind: "turn", d1: 24, len: 40, allow: 0.2, springs: 0, chamfer: 0, measure: true });
const groove = op({ kind: "groove", d1: 24, at: -10, width: 3, tip: 3, corner: "left", peck: 1, dwell: 2 });
const all = [turn, groove,
  op({ kind: "face", amount: 1, allow: 0.1, inner: 0 }),
  op({ kind: "thread", pitch: 1.5, len: 20, hand: "rh", starts: 1, depth: 0.92, cuts: 6, springs: 1, flank: true, label: null }),
  op({ kind: "taper", small: 20, large: 28, len: 30, allow: 0.2, measure: true }),
  op({ kind: "chamfer", size: 1, angle: 45, at: 0 }),
  op({ kind: "part", d1: 0, at: -20, tip: 3, corner: "left", peck: 2, slowBelow: 8, slowFeed: 0.03, centre: false })];

test("the finished part has the numbers of the operation", () => {
  expect(finished(turn, -49)).toEqual([{ z0: -49, z1: -40, r0: 15, r1: 15 }, { z0: -40, z1: 0, r0: 12, r1: 12 }]);
  expect(finished(op({ ...turn, chamfer: 2 }), -49).at(-1)).toEqual({ z0: -2, z1: 0, r0: 12, r1: 10 });
  expect(finished(groove, -20).map((s) => [s.z0, s.z1, s.r0])).toEqual([[-20, -13, 15], [-13, -10, 12], [-10, 0, 15]]);
});

test("every part is in one piece from left to right and inside the workpiece", () => {
  for (const o of all) {
    const left = leftEnd(o, 60), list = finished(o, left);
    expect(list[0].z0).toBeCloseTo(left);
    list.forEach((s, i) => {
      expect(s.z1).toBeGreaterThan(s.z0);
      if (i) expect(s.z0).toBeCloseTo(list[i - 1].z1);
      expect(Math.max(s.r0, s.r1)).toBeLessThanOrEqual(15);
      expect(Math.min(s.r0, s.r1)).toBeGreaterThanOrEqual(0);
    });
    expect(section(list)).not.toContain("NaN");
  }
});

test("numbers that make no sense yet are still drawn", () => {
  for (const o of all) for (const wrong of [{ d1: 90, len: -5, at: 40 }, { len: 0, pitch: 0, width: 0, tip: 0 }, { d0: 0, angle: 90 }, { len: 9000, depth: 99 }]) {
    const bad = { ...o, ...wrong } as Operation, left = leftEnd(bad, 60);
    for (const q of surface(finished(bad, left), 30)) for (const p of q.points) expect(p.every(Number.isFinite)).toBe(true);
  }
});

test("the matrix of the cut face is the projection", () => {
  const [a, b, c, d] = UPRIGHT, [x, y] = project(-7, 4, 0);
  expect(a * -7 + c * 4).toBeCloseTo(x);
  expect(b * -7 + d * 4).toBeCloseTo(y);
});

test("the surface stays inside the room kept for it, and every shade is valid", () => {
  const [x0, x1, y0, y1] = extent(-49, 0, 15);
  for (const q of surface(finished(turn, -49))) {
    expect(q.light).toBeGreaterThanOrEqual(0);
    expect(q.light).toBeLessThanOrEqual(1);
    for (const [x, y] of q.points) {
      expect(x).toBeGreaterThan(x0 - 0.2); expect(x).toBeLessThan(x1 + 0.2);
      expect(y).toBeGreaterThan(y0 - 0.2); expect(y).toBeLessThan(y1 + 0.2);
    }
  }
});

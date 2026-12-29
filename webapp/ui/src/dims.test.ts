import { expect, test } from "bun:test";
import { dims, spread } from "./dims";
import { removal, threadBand } from "./Path";
import { plan, type Machine, type Operation } from "./plan";

const m: Machine = { xMotor: true, zAccel: 100, zMax: 50, xAccel: 100, xMax: 20, maxRpm: 3500, compound: 29.5, jaws: 60 };
const common = { rpm: 260, feed: 0.2, finish: 0.08, doc: 1, clear: 1, nose: 0.2, d0: 30 };
const same = (mm: number) => mm;
const turning = { ...common, kind: "turn", d1: 24, len: 40, allow: 0.2, springs: 0, chamfer: 0, measure: true } as Operation;
const threading = { ...common, kind: "thread", pitch: 1.5, len: 20, hand: "rh", starts: 1, depth: 0.92, cuts: 6, springs: 1, flank: true, label: null } as Operation;

test("dimensions lie on the edges they name", () => {
  const at = Object.fromEntries(dims(turning).map((d) => [d.key, d]));
  expect(at.d1).toMatchObject({ along: "x", from: 0, to: 12 });
  expect(at.d0).toMatchObject({ along: "x", from: 0, to: 15 });
  expect(at.len).toMatchObject({ along: "z", from: -40, to: 0 });
  expect(at.doc.quiet).toBe(true);
});

test("labels move apart, keep their order and stay inside", () => {
  expect(spread([10, 100], 20, 200)).toEqual([10, 100]);
  expect(spread([50, 50, 45], 20, 200)).toEqual([65, 85, 45]);
  expect(spread([195, 190], 20, 200)).toEqual([200, 180]);
  expect(spread([], 20, 200)).toEqual([]);
});

test("what comes off is marked until it is off", () => {
  const p = plan(turning, m);
  expect(p.problems).toEqual([]);
  expect(removal(p, 60, 0, "1", same, same)).toContain("-12.0");
  expect(removal(p, 60, p.blocks.length, "1", same, same)).toBe("");
  expect(removal(p, 60, Infinity, "1", same, same)).toBe("");
  expect(removal(plan({ ...turning, d1: 40 } as Operation, m), 60, 0, "1", same, same)).toBe("");
});

test("a thread is marked to its depth until its first cut", () => {
  const p = plan(threading, m), first = p.blocks.findIndex((b) => b[0] === "t");
  expect(threadBand(p, 0, same, same, true)).toBe("M-20.0,14.1H0.0V15.0H-20.0Z");
  expect(threadBand(p, first, same, same)).toContain("V-14.1");
  expect(threadBand(p, first + 1, same, same)).toBe("");
});

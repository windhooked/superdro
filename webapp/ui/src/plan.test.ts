import { describe, expect, test } from "bun:test";
import { roundRpm, suggest } from "./cutting";
import { MAX_BLOCKS, moves, noseShift, passAt, plan, runIn, runOut, shape, taperAngle, type Machine, type Operation, type Plan } from "./plan";

const M: Machine = { xMotor: true, zAccel: 100, zMax: 50, xAccel: 100, xMax: 20, maxRpm: 3500, compound: 29.5, jaws: 60 };
const HAND = { ...M, xMotor: false };
const all = { rpm: 400, feed: 0.2, finish: 0.08, doc: 1, clear: 1, nose: 0.4 };
const OPS = {
  turn: { ...all, kind: "turn", d0: 30, d1: 24, len: 40, allow: 0.2, springs: 1, chamfer: 0, measure: true },
  chamfered: { ...all, kind: "turn", d0: 30, d1: 24, len: 40, allow: 0.2, springs: 0, chamfer: 1, measure: false },
  face: { ...all, kind: "face", d0: 30, amount: 2.5, allow: 0.1, inner: 0 },
  thread: { ...all, kind: "thread", d0: 12, pitch: 1.75, len: 20, hand: "rh", starts: 1, depth: 1.073, cuts: 6, springs: 1, flank: true, label: "M12" },
  left: { ...all, kind: "thread", d0: 12, pitch: 1.75, len: 20, hand: "lh", starts: 1, depth: 1.073, cuts: 6, springs: 1, flank: true, label: null },
  starts: { ...all, kind: "thread", d0: 20, pitch: 2, len: 20, hand: "rh", starts: 2, depth: 1.2, cuts: 6, springs: 1, flank: false, label: null },
  taper: { ...all, kind: "taper", d0: 30, small: 20, large: 30, len: 40, allow: 0.2, measure: false },
  shouldered: { ...all, kind: "taper", d0: 30, small: 20, large: 26, len: 40, allow: 0.2, measure: true },
  chamfer: { ...all, kind: "chamfer", d0: 30, size: 2.5, angle: 45, at: 0 },
  groove: { ...all, kind: "groove", d0: 30, d1: 24, at: -10, width: 3, tip: 3, corner: "left", peck: 1, dwell: 2 },
  wide: { ...all, kind: "groove", d0: 30, d1: 24, at: -10, width: 10, tip: 3, corner: "right", peck: 1, dwell: 2 },
  part: { ...all, kind: "part", d0: 30, d1: 0, at: -20, tip: 3, corner: "left", peck: 2, slowBelow: 8, slowFeed: 0.03, centre: false },
} satisfies Record<string, Operation>;

const good = (op: Operation, m: Machine): Plan => {
  const p = plan(op, m);
  expect(p.problems).toEqual([]);
  return p;
};
/** The planned radius at this Z. */
const at = (p: Plan, z: number, done?: number) => { const s = shape(p, 60, done, 1200); return s.r[Math.floor(-z / s.step)]; };

const cases: [string, Operation, Machine][] = [
  ...Object.entries(OPS).map(([n, op]): [string, Operation, Machine] => [`${n}, X motor`, op, M]),
  ...(["turn", "face", "thread", "left", "starts"] as const).map((n): [string, Operation, Machine] => [`${n}, X by hand`, OPS[n], HAND]),
];

describe("every operation", () => {
  test.each(cases)("%s: no rapid enters the workpiece, and it ends clear of it", (_, op, m) => {
    const p = good(op, m);
    const [sx, sz] = p.stock.map((v) => v / 1000);
    expect(p.blocks.length).toBeLessThanOrEqual(MAX_BLOCKS);
    for (const { from, to, kind } of moves(p)) {
      expect(from[0] === to[0] || from[1] === to[1] || kind === "cut").toBe(true); // one axis at a time
      if (kind !== "rapid") continue;
      const beside = Math.min(from[1], to[1]) < sz;
      if (from[1] !== to[1]) expect(from[0] >= sx || !beside).toBe(true);
      else if (to[0] < from[0]) expect(to[0] >= sx || from[1] >= sz || op.kind === "groove" || op.kind === "part").toBe(true);
    }
    const last = moves(p).at(-1)!;
    expect(last.to[0]).toBeGreaterThan(sx);
    for (const b of p.blocks) for (const v of b) if (typeof v === "number") expect(Number.isInteger(v)).toBe(true);
    if (!m.xMotor) expect(p.blocks.some((b) => (b[0] === "r" && b[1] === "x") || (b[0] === "t" && b[3] > 0))).toBe(false);
    else expect(p.blocks.some((b) => b[0] === "x" || b[0] === "k")).toBe(false);
    for (const b of p.blocks) expect(JSON.stringify({ cmd: "cycle_add", i: 255, b }).length).toBeLessThan(255);
    expect(p.passes.length).toBeGreaterThan(0);
  });
  test.each(cases)("%s: everything is inside the box", (_, op, m) => {
    const p = good(op, m), [x0, x1, z0, z1] = p.box;
    for (const { to } of moves(p)) {
      expect(to[0] * 1000).toBeGreaterThanOrEqual(x0 - 1e-6); expect(to[0] * 1000).toBeLessThanOrEqual(x1 + 1e-6);
      expect(to[1] * 1000).toBeGreaterThanOrEqual(z0 - 1e-6); expect(to[1] * 1000).toBeLessThanOrEqual(z1 + 1e-6);
    }
  });
});

describe("turning", () => {
  test("the passes of the example", () => {
    for (const m of [M, HAND]) {
      const p = good(OPS.turn, m);
      const deep = p.blocks.filter((b) => b[0] === "c" && b[2] < 0 && b[1] < 15000).map((b) => b[1]);
      expect([...new Set(deep)]).toEqual([14067, 13133, 12200, 12000]);
      expect(p.passes.map((q) => q.name)).toEqual(["Rough", "Rough", "Rough", "Finish", "Spring"]);
    }
  });
  test("roughing keeps away from the shoulder, finishing cuts it", () => {
    const p = good(OPS.turn, M);
    const ends = p.blocks.filter((b) => b[0] === "c").map((b) => b[2]);
    expect(ends).toEqual([-39800, -39800, -39800, -40000, -40000, -40000, -40000]);
    expect(at(p, -20)).toBeCloseTo(12, 6);
    expect(at(p, -41)).toBeCloseTo(15, 6);
  });
  test("the pause to measure cannot be skipped", () => {
    expect(good(OPS.turn, HAND).blocks).toContainEqual(["w", "measure", 0]);
    expect(good({ ...OPS.turn, measure: false }, M).blocks.some((b) => b[0] === "w" && b[2] === 0)).toBe(false);
  });
  test("no pass is deeper than asked", () => {
    for (const doc of [0.3, 0.7, 1, 2.8, 5]) {
      const x = [15, ...good({ ...OPS.turn, doc }, M).blocks.filter((b) => b[0] === "c" && b[1] < 15000).map((b) => Number(b[1]) / 1000)];
      for (let i = 1; i < x.length; i++) expect(x[i - 1] - x[i]).toBeLessThanOrEqual(doc + 0.001);
    }
  });
  test("the edge is broken", () => {
    const p = good(OPS.chamfered, M);
    expect(at(p, -0.5)).toBeLessThan(11.6);
    expect(at(p, -1.5)).toBeCloseTo(12, 6);
  });
});

test("facing removes the end, a little past the centre", () => {
  const p = good(OPS.face, M);
  expect(at(p, -1)).toBe(0);
  expect(at(p, -2.6)).toBe(15);
  expect(p.box[0]).toBe(-400);
  expect(good(OPS.face, HAND).blocks.filter((b) => b[0] === "x")).toHaveLength(4);
});

describe("threading", () => {
  test("room to catch up and to stop, as in the documentation", () => {
    expect(runIn(1.75, 300, M)).toBeCloseTo(2.3, 1);
    expect(runIn(1.75, 600, M)).toBeCloseTo(9.2, 1);
    expect(runOut(1.75, 600, M)).toBeCloseTo(1.5, 1);
  });
  test("every pass starts far enough away, and none begins at another place", () => {
    for (const m of [M, HAND]) {
      const p = good(OPS.thread, m);
      const starts: number[] = [];
      let z = 0;
      for (const b of p.blocks) { if (b[0] === "r" && b[1] === "z") z = b[2]; if (b[0] === "t") { starts.push(z / 1000); expect(b[1]).toBe(-20000); } }
      expect(starts).toHaveLength(7);
      expect(Math.min(...starts)).toBeGreaterThan(runIn(1.75, 440, m));
      expect(starts[6]).toBe(starts[5]); // the spring pass repeats the last one
      const along = (Math.max(...starts) - Math.min(...starts));
      expect(along).toBeCloseTo(m.xMotor ? (1.073 - 1.073 / Math.sqrt(6)) * Math.tan((29.5 * Math.PI) / 180) : 0, 2);
    }
  });
  test("the tool pulls out to where it is clear", () => {
    let x = 0;
    for (const b of good(OPS.thread, M).blocks) {
      if (b[0] === "r" && b[1] === "x") x = b[2];
      if (b[0] === "t") expect(x + b[3]).toBe(7000);
    }
  });
  test("a left-hand thread goes away from the chuck and says it needs a groove", () => {
    const p = good(OPS.left, HAND);
    expect(p.blocks.filter((b) => b[0] === "t").every((b) => Number(b[1]) > 0)).toBe(true);
    expect(p.notes[0]).toContain("groove");
  });
  test("several starts: all at one depth first, and the slide moves by the lead", () => {
    const p = good(OPS.starts, M);
    expect(p.blocks.filter((b) => b[0] === "t").map((b) => b[2]).slice(0, 4)).toEqual([0, 1, 0, 1]);
    expect(p.pitch).toBe(40000);
    expect(p.passes).toHaveLength(14);
  });
});

describe("tapers", () => {
  test("the nose radius: 0.067 mm on the diameter at 5 degrees", () => {
    expect(noseShift(0.4, 5) * 2).toBeCloseTo(0.067, 3);
    expect(noseShift(0.4, 0)).toBe(0);
    expect(taperAngle(20, 30, 40)).toBeCloseTo(7.125, 3);
  });
  test("a sharp tool leaves exactly the taper, a round one is moved for it", () => {
    for (const op of [OPS.taper, OPS.shouldered]) {
      const sharp = good({ ...op, nose: 0 }, M);
      for (const z of [-0.5, -10, -30]) expect(at(sharp, z)).toBeCloseTo(10 + ((op.large / 2 - 10) * -z) / 40, 1);
      expect(at(good(op, M), -10)).toBeLessThan(at(sharp, -10));
    }
    expect(at(good(OPS.shouldered, M), -41)).toBe(15);
  });
  test("roughing never cuts into the taper", () => {
    const p = good({ ...OPS.taper, nose: 0 }, M);
    const rough = p.passes.at(-1)!.from;
    for (let z = -0.5; z > -38; z -= 0.5) expect(at(p, z, rough)).toBeGreaterThan(10 + (5 * -z) / 40 + 0.15);
  });
  test("chamfer", () => {
    const p = good({ ...OPS.chamfer, nose: 0 }, M);
    expect(at(p, -0.025)).toBeCloseTo(12.5, 1);
    expect(at(p, -1.25)).toBeCloseTo(13.75, 1);
    expect(at(p, -2.7)).toBe(15);
    expect(p.passes).toHaveLength(3);
  });
});

describe("grooving and parting", () => {
  test("the groove is where it should be, with either corner", () => {
    for (const op of [OPS.groove, OPS.wide]) for (const corner of ["left", "right"] as const) {
      const p = good({ ...op, corner }, M);
      expect(at(p, -9.9)).toBe(15);
      expect(at(p, -10.1)).toBe(12);
      expect(at(p, -10 - op.width + 0.1)).toBe(12);
      expect(at(p, -10 - op.width - 0.1)).toBe(15);
    }
  });
  test("parting always stops before the last 2 mm, and slows down", () => {
    const p = good(OPS.part, M);
    const wait = p.blocks.findIndex((b) => b[0] === "w" && b[1] === "part" && b[2] === 0);
    const before = p.blocks.slice(0, wait).filter((b) => b[0] === "c").at(-1)!;
    expect(before[1]).toBe(1000);
    expect(before[3]).toBe(30);
    expect(at(p, -20.1)).toBe(0);
    expect(at(p, -19.9)).toBe(15);
  });
});

test("what does not work is said, with the number that causes it", () => {
  const why = (op: Operation, m = M) => plan(op, m).problems.map((q) => q.field);
  expect(why({ ...OPS.turn, d1: 31 })).toContain("d1");
  expect(why({ ...OPS.turn, len: 59 })).toEqual(["len"]);
  expect(why({ ...OPS.turn, rpm: 4000 })).toEqual(["rpm"]);
  expect(why(OPS.taper, HAND)).toEqual([undefined]);
  expect(why(OPS.chamfered, HAND)).toEqual(["chamfer"]);
  expect(why({ ...OPS.part, centre: true })).toEqual(["centre"]);
  expect(why({ ...OPS.groove, width: 2 })).toEqual(["width"]);
  expect(why({ ...OPS.thread, rpm: 3000 }).at(-1)).toBe("rpm");
  expect(plan({ ...OPS.turn, doc: 0.02 }, M).problems[0].text).toContain("Too many moves");
});

test("passes are found from the block that runs", () => {
  const p = good(OPS.turn, M);
  expect(passAt(p, 0)).toBe(0);
  expect(passAt(p, p.passes[2].from)).toBe(2);
  expect(passAt(p, 999)).toBe(p.passes.length - 1);
});

test("suggested values", () => {
  const limits = { maxRpm: 1500, zAccel: 100, zMax: 50 };
  expect(suggest("turn", "steel", "hss", 30, limits).rpm).toBe(260);
  expect(suggest("turn", "aluminium", "carbide", 10, limits).rpm).toBe(1500);
  expect(suggest("groove", "steel", "hss", 30, limits)).toMatchObject({ rpm: 130, feed: 0.05 });
  const t = suggest("thread", "aluminium", "carbide", 12, limits, 1.75);
  expect(runIn(1.75, t.rpm * 1.1, M)).toBeLessThanOrEqual(6);
  expect(roundRpm(1273)).toBe(1200);
});

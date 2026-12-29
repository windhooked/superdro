import { describe, expect, test } from "bun:test";
import { covered, jawColumn, jawFaces, shownRpm, smear } from "./jaws";

const size = (turn: number) => jawFaces(turn, 15, 25, 8).map((f) => f.to - f.from);

describe("jaws", () => {
  test("a jaw shows its narrow end from above and its full height from the side", () => {
    expect(size(0)[0]).toBeCloseTo(8);
    expect(size(0)[1]).toBeCloseTo(0);
    expect(size(0.25)[0]).toBeCloseTo(0);
    expect(size(0.25)[1]).toBeCloseTo(10);
  });
  test("the two visible faces meet, at every angle of the front half", () => {
    for (let a = -0.24; a < 0.25; a += 0.01) {
      const [end, side] = jawFaces(a, 15, 25, 8);
      expect(Math.min(Math.abs(end.from - side.to), Math.abs(end.to - side.from))).toBeCloseTo(0);
    }
  });
  test("turning forward, the jaw on top moves toward the operator", () => {
    expect(jawFaces(0.05, 15, 25, 8)[0].from).toBeGreaterThan(jawFaces(0, 15, 25, 8)[0].from);
  });

  // The pixel on the axis, with a jaw of steel in front of it or the workpiece
  const column = (turn: number, smeared: number) => {
    const out = new Uint8ClampedArray(4 * 80);
    jawColumn(out, new Uint8ClampedArray(out.length), { bar: 15, outer: 25, width: 8, edge: 1 }, turn, smeared);
    return out;
  };
  const middle = (c: Uint8ClampedArray) => [...c.slice(4 * 40, 4 * 40 + 3)];
  test("a jaw covers the workpiece in front of it and is hidden behind it", () => {
    expect(middle(column(0.5, 0))).not.toEqual(middle(column(0, 0)));
    expect(middle(column(0.5, 0))).toEqual(middle(column(0.5 + 0.02, 0)));
  });
  test("smeared over a third of a turn, the picture is the same at every angle", () => {
    const a = column(0, 1 / 3), b = column(0.1, 1 / 3);
    expect(Math.max(...a.map((v, i) => Math.abs(v - b[i])))).toBeLessThan(26);
  });
});

describe("speed", () => {
  test("slow turning is shown as it is, fast turning never seems to go backwards", () => {
    expect(shownRpm(60)).toBe(60);
    expect(shownRpm(-60)).toBe(-60);
    // Less than half the distance between two jaws, even at 20 pictures a second
    for (const rpm of [100, 424, 3500]) expect(shownRpm(rpm) / 60 / 20).toBeLessThan(1 / 6);
  });
  test("the faster, the more smeared, up to nearly the distance between two jaws", () => {
    expect(smear(0)).toBe(0);
    let before = 0;
    for (let rpm = 10; rpm < 4000; rpm += 10) {
      expect(smear(rpm)).toBeGreaterThan(before - 1e-9);
      before = smear(rpm);
    }
    expect(before).toBeCloseTo(0.3);
  });
  test("a mark covers its share of the smear", () => {
    expect(covered(-0.005, 0.02, 0.01)).toBeCloseTo(1);
    expect(covered(0.1, 0.02, 0.01)).toBeCloseTo(0);
    expect(covered(0.123, 0.02, 1 / 3)).toBeCloseTo(0.12);
  });
});

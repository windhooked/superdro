import { expect, test } from "bun:test";
import { bounds } from "./Charts";
import { stopping } from "./Jog";
import { limit, stepScale } from "./Lathe";
import { press, problem } from "./Pad";

const type = (keys: string[], a = {}) => keys.reduce((t, k) => press(t, k, a), "");

test("number pad", () => {
  expect(type(["1", "2", ".", "5"])).toBe("12.5");
  expect(type([".", "5"])).toBe("0.5");
  expect(type(["0", "0", "7"])).toBe("7");
  expect(type(["1", ".", "2", ".", "3"])).toBe("1.23");
  expect(type(["4", "sign"], { signed: true })).toBe("-4");
  expect(type(["sign", ".", "5", "sign"], { signed: true })).toBe("0.5");
  expect(type(["4", "sign"])).toBe("4");
  expect(type(["4", "."], { whole: true })).toBe("4");
  expect(type(["4", "2", "back"])).toBe("4");
});

test("number pad refuses what is out of range, and an empty entry", () => {
  expect(problem("", {})).toBe("");
  expect(problem("-", {})).toBe("");
  expect(problem("5", { min: 1, max: 4 })).toBe("At most 4");
  expect(problem("0.5", { min: 1 })).toBe("At least 1");
  expect(problem("2", { min: 1, max: 4 })).toBeNull();
});

test("travel limits move with the readout", () => {
  expect(limit(10, null, -500)).toBeNull();
  expect(limit(10, undefined, -500)).toBeNull();
  expect(limit(10, 0, -500)).toBe(-490); // homed here, then preset to 10
  expect(limit(-20, -30, 0)).toBe(10);
});

test("the picture's scale goes in steps", () => {
  expect(stepScale(4.1)).toBe(stepScale(4.6));
  expect(stepScale(5)).toBeLessThanOrEqual(5);
});

test("chart bounds hold the data and are never flat", () => {
  for (const v of [[416, 424], [0, 0], [-83.2, 6], [0.001, 0.002]]) {
    const [lo, hi] = bounds(v, 0.1);
    expect(lo).toBeLessThanOrEqual(Math.min(...v) + 1e-9);
    expect(hi).toBeGreaterThanOrEqual(Math.max(...v) - 1e-9);
    expect(hi - lo).toBeGreaterThanOrEqual(0.1 - 1e-9);
  }
});

test("stopping distance", () => expect(stopping(50, 100)).toBe(12.5));

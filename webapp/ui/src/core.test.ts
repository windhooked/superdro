import { describe, expect, test } from "bun:test";
import { faultText, phaseOf, type Status } from "./machine";
import { samePitch, schedule, SIZES, suggestPasses, threadDepth } from "./threads";
import { cuttingSpeed, positionText, short, toDisplay, toMachine } from "./units";

const at = (more: Partial<Status>): Status =>
  ({ pos: { x: 0, z: 0 }, rpm: 0, state: "idle", pitch: 0, dir: "rh", els_state: "idle", ...more });

describe("phase", () => {
  test("power feed and an armed thread are not idle, though the controller's state says so", () => {
    expect(phaseOf(at({ els_state: "feed_engaged" }))).toBe("feed");
    expect(phaseOf(at({ els_state: "threading_armed" }))).toBe("armed");
  });
  test("an E-stop and an alarm come first", () => {
    expect(phaseOf(at({ estop: true, state: "alarm", els_state: "threading_engaged" }))).toBe("estop");
    expect(phaseOf(at({ state: "alarm", els_state: "fault" }))).toBe("fault");
  });
  test("no status is offline, an unknown state is busy", () => {
    expect(phaseOf(null)).toBe("offline");
    expect(phaseOf(at({ els_state: "taper_engaged" }))).toBe("busy");
  });
  test("every alarm has words", () => {
    expect(faultText("soft_limit")).toContain("travel limit");
    expect(faultText("something_new")).toBe("something new");
    expect(faultText("none")).toContain("stopped");
  });
});

describe("units", () => {
  const all = [{ unit: "mm", diameter: true }, { unit: "mm", diameter: false }, { unit: "in", diameter: true }, { unit: "in", diameter: false }] as const;
  test("what is typed comes back as typed", () => {
    for (const v of all) for (const axis of ["x", "z"] as const) expect(toDisplay(axis, toMachine(axis, 1.25, v), v)).toBeCloseTo(1.25, 9);
  });
  test("only X doubles, and only as a diameter", () => {
    expect(toDisplay("x", 10, all[0])).toBe(20);
    expect(toDisplay("x", 10, all[1])).toBe(10);
    expect(toDisplay("z", 10, all[0])).toBe(10);
    expect(toDisplay("z", 25.4, all[2])).toBeCloseTo(1, 9);
  });
  test("signs", () => {
    expect(positionText(-1.5, "mm")).toBe("\u22121.500");
    expect(positionText(-0.0001, "mm")).toBe("+0.000");
    expect(positionText(1, "in")).toBe("+1.0000");
    expect(short(-2.5)).toBe("\u22122.5");
  });
  test("cutting speed", () => expect(cuttingSpeed(12.5, 1000)).toBeCloseTo(78.54, 2));
});

describe("threads", () => {
  test("schedule reaches the depth with equal chip areas", () => {
    const s = schedule(1.2, 6, 2, 29.5);
    expect(s).toHaveLength(8);
    expect(s[5].depth).toBeCloseTo(1.2, 9);
    expect(s.reduce((sum, p) => sum + p.cut, 0)).toBeCloseTo(1.2, 9);
    expect(s[1].depth ** 2 - s[0].depth ** 2).toBeCloseTo(s[4].depth ** 2 - s[3].depth ** 2, 9);
    expect(s[7]).toMatchObject({ spring: true, cut: 0 });
    expect(s[5].compound).toBeCloseTo(1.2 / Math.cos((29.5 * Math.PI) / 180), 9);
  });
  test("depth and passes", () => {
    expect(threadDepth(2, "external")).toBeCloseTo(1.2268, 4);
    expect(threadDepth(2, "internal")).toBeCloseTo(1.0826, 4);
    expect([0.2, 0.5, 1, 1.4, 2, 3].map(suggestPasses)).toEqual([3, 4, 5, 6, 7, 8]);
  });
  test("a size is found again from the three decimals the controller reports", () => {
    for (const s of [...SIZES.imperial.coarse, ...SIZES.imperial.fine]) expect(samePitch(s.pitch, Number(s.pitch.toFixed(3)))).toBe(true);
  });
});

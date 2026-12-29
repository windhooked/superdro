import { afterAll, beforeEach, describe, expect, test } from "bun:test";
import { dims } from "./dims";
import type { Status } from "./machine";
import { type Block, plan, type Operation } from "./plan";

// The tablet's link stands in for the controller
const sent: Record<string, unknown>[] = [];
let answer: (c: Record<string, any>) => object | null = () => ({ ok: true });
(globalThis as any).window = {
  SuperDRONative: {
    ready() {}, connect() {},
    send(json: string) {
      const c = JSON.parse(json), a = answer(c);
      sent.push(c);
      if (a) queueMicrotask(() => link.receive(JSON.stringify({ ack: c.cmd, ...(c.cmd === "cycle_add" ? { i: c.i } : {}), ...a })));
    },
  },
};
const link = await import("./link");
const c = await import("./cycles");
const view = await import("./CycleView");
const { activeTool, reading: _, tools, unit, diameter, work, job } = await import("./store");

const status = (more: Partial<Status>) => link.receive(JSON.stringify({ pos: { x: 17, z: 3 }, rpm: 260, state: "idle", pitch: 0, dir: "rh", els_state: "idle", ...more }));
const cyc = (blk: number, more: object = {}) => ({ id: c.loaded.value!.id, blk, n: 9, wait: "none", why: "none", pause: true, ...more }) as Status["cyc"];

afterAll(() => { delete (globalThis as any).window; });

beforeEach(() => {
  sent.length = 0;
  answer = () => ({ ok: true });
  link.receive('{"meta":"connected","serial":true}');
  link.receive('{"ack":"config_list","ok":true,"params":{"spindle_max_rpm":3500,"x_motor":true}}');
  work.value = { d: 30, len: 60 };
  unit.value = "mm"; diameter.value = true; job.value = "cycle";
  c.choose("turn"); c.set("d1", 24);
  link.notice.value = null;
  status({});
  sent.length = 0;
});

describe("loading", () => {
  test("every block arrives, then the check", async () => {
    expect(await c.check()).toBe(true);
    const names = sent.map((s) => s.cmd);
    expect(names[0]).toBe("cycle_begin");
    expect(names.slice(-2)).toEqual(["cycle_pause", "cycle_check"]);
    const p = c.loaded.value!.plan;
    expect(sent.filter((s) => s.cmd === "cycle_add").map((s) => s.b)).toEqual(p.blocks as unknown[]);
    expect(sent[0]).toMatchObject({ n: p.blocks.length, stock: [15000, 0] });
    for (const s of sent) expect(JSON.stringify(s).length).toBeLessThan(256);
  });
  test("a refusal names the pass, and nothing stays loaded", async () => {
    answer = (x) => (x.cmd === "cycle_check" ? { ok: false, err: "outside the Z travel limits", i: 3 } : { ok: true });
    expect(await c.check()).toBe(false);
    expect(c.refusal.value).toBe("Rough, move 4: outside the Z travel limits.");
    expect(c.loaded.value).toBe(null);
    expect(link.notice.value).toBe(null); // said in its place, not twice
  });
  test("a lost answer is asked for again", async () => {
    let lost = 0;
    answer = (x) => (x.cmd === "begin" && !lost++ ? null : { ok: true });
    const a = await link.ask({ cmd: "begin" }, 3, 20);
    expect(a.ok).toBe(true);
    expect(sent).toHaveLength(2);
    answer = () => null;
    expect((await link.ask({ cmd: "begin" }, 2, 10)).err).toContain("no answer");
  });
  test("a changed number takes a checked cycle away", async () => {
    await c.check();
    status({ els_state: "cycle_ready", cyc: cyc(0) });
    sent.length = 0;
    c.set("d1", 22);
    expect(sent).toEqual([{ cmd: "cycle_stop" }]);
    expect(c.loaded.value).toBe(null);
  });
});

describe("cutting values", () => {
  test("a changed speed is kept as a cutting speed, for this material", () => {
    c.set("rpm", 400);
    expect(c.op.value.rpm).toBe(400);
    c.set("d0", 60);
    expect(c.op.value.rpm).toBe(200);
    c.chooseMaterial("brass");
    expect(c.changed.value).toBe(false);
    c.chooseMaterial("steel");
    expect(c.changed.value).toBe(true);
    c.useSuggestion();
    c.set("d0", 30);
    expect(c.op.value.rpm).toBe(260);
  });
  test("the width of a grooving tool belongs to the tool", () => {
    tools.value = [{ number: 4, label: "", xOffset: 0, zOffset: 0, type: "carbide" }];
    activeTool.value = 4;
    c.choose("groove");
    c.set("tip", 2);
    expect(tools.value[0].width).toBe(2);
    expect(c.op.value).toMatchObject({ tip: 2, nose: 0.4 });
    activeTool.value = null; tools.value = [];
  });
});

describe("what the operator reads", () => {
  test("from the check to the end of a pass", async () => {
    await c.check();
    status({ els_state: "cycle_ready", cyc: cyc(0), rpm: 900 });
    expect(view.cycleWords().detail).toContain("Run the spindle forward at 221 to 286 rpm");
    const cut = c.loaded.value!.plan.blocks.findIndex((b) => b[0] === "c");
    status({ els_state: "cycle_run", cyc: cyc(cut), pos: { x: 14.067, z: -9.8 } });
    expect(view.cycleWords()).toEqual({ title: "Pass 1 of 4, rough", detail: "To Z \u221239.800, 30.000 mm to go" });
    status({ els_state: "cycle_hold", cyc: cyc(cut, { why: "position", off: [0, 120] }) });
    expect(view.cycleWords().detail).toContain("Z 0.12 mm");
    status({ els_state: "cycle_wait", cyc: cyc(cut + 3, { wait: "pass" }) });
    expect(view.cycleWords()).toEqual({ title: "Rough pass done", detail: "Next: rough at Ø 26.266." });
  });
  test("a cycle from another screen is not taken for ours", async () => {
    await c.check();
    status({ els_state: "cycle_run", cyc: { ...cyc(2)!, id: 5 } });
    expect(c.shown.value).toBe(null);
    expect(view.cycleWords().detail).toContain("another screen");
  });
  test("dialling: near enough, too deep, clear", () => {
    const blocks: Block[] = [["x", 14000, 10], ["k", 16000]];
    const p = { ...plan(c.op.value, c.machine.value), blocks };
    const at = (blk: number, x: number) => view.dialling(p, { id: 1, blk, n: 2, wait: "dial", why: "none", pause: true }, x)!;
    expect(at(0, 14.5)).toMatchObject({ ok: false, deep: false });
    expect(at(0, 14.01).ok).toBe(true);
    expect(at(0, 13.98)).toMatchObject({ ok: false, deep: true });
    expect(at(1, 15.9).ok).toBe(false);
    expect(at(1, 16.4)).toMatchObject({ ok: true, left: 0 });
    expect(view.dialling(null, null, 3)).toBe(null);
  });
  test("every field of a form belongs to its operation", () => {
    for (const k of Object.keys(c.NAMES) as (keyof typeof c.NAMES)[]) {
      c.choose(k);
      for (const f of view.fieldsOf(k)) expect((c.op.value as any)[f.key]).toBeDefined();
      expect(c.shown.value!.problems).toEqual([]);
      expect(c.describe(c.op.value)).not.toContain("NaN");
    }
  });
  test("every dimension in a drawing belongs to a field, and says the same", () => {
    for (const k of Object.keys(c.NAMES) as (keyof typeof c.NAMES)[]) {
      c.choose(k);
      const o = c.op.value, keys = dims(o).map((d) => d.key);
      expect(new Set(keys).size).toBe(keys.length);
      for (const key of keys) {
        if (key !== "angle") expect(view.fieldsOf(k).map((f) => f.key)).toContain(key);
        expect(view.dimText(o, key)).toMatch(/^(Ø )?\u2212?[\d.]+°?$/);
      }
    }
    c.choose("turn");
    expect(view.dimText(c.op.value, "d1")).toBe("Ø 24");
    diameter.value = false;
    expect(view.dimText(c.op.value, "d1")).toBe("R 12");
    unit.value = "in"; diameter.value = true;
    expect(view.dimText(c.op.value, "len")).toBe("1.5748");
  });
  test("setting up fills the page until the cycle is checked, and again after a stop", async () => {
    expect(view.settingUp()).toBe(true);
    await c.check();
    status({ els_state: "cycle_ready", cyc: cyc(0) });
    expect(view.settingUp()).toBe(false);
    status({});
    expect(view.settingUp()).toBe(true);
    status({ estop: true, els_state: "fault" } as Partial<Status>);
    expect(view.settingUp()).toBe(false);
  });
  test("inch sizes", () => {
    expect(view.inches("3/4-10")).toBe(0.75);
    expect(view.inches("1-8")).toBe(1);
  });
});

describe("saved operations", () => {
  test("open brings back the numbers, not the cycle", async () => {
    c.saved.value = [];
    c.set("d1", 21); c.set("rpm", 300);
    await c.check();
    const { id, plan: p } = c.loaded.value!;
    c.save(true, p.op, id); c.save(true, p.op, id);
    expect(c.saved.value).toHaveLength(1);
    c.choose("face"); work.value = { d: 50, len: 60 };
    c.open(c.saved.value[0]);
    expect(c.op.value as Operation).toEqual(p.op);
    expect(c.loaded.value).toBe(null);
    expect(c.savedName(c.saved.value[0])).toBe("Turning Ø 30 to 21 × 40");
  });
  test("pinned ones stay, of the others the newest", () => {
    const list = Array.from({ length: 6 }, (_, i) => ({ id: i, pinned: i === 5 }) as (typeof c.saved.value)[number]);
    expect(c.keepNewest(list, 2).map((s) => s.id)).toEqual([0, 1, 5]);
  });
});

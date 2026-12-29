// Turning cycles: what the operator has filled in, loading it into the controller, and what
// has been made. The planner is in plan.ts.

import { computed, effect, signal } from "@preact/signals";
import { MATERIALS, suggest, type Material, type ToolKind } from "./cutting";
import { ask, last, params, phase, record, send } from "./link";
import { inCycle, say } from "./machine";
import { passAt, plan, type Kind, type Machine, type Operation, type Plan } from "./plan";
import { activeTool, kept, tools, unit, work } from "./store";
import { suggestPasses, threadDepth } from "./threads";
import { length, short } from "./units";

type Inputs = Record<string, unknown>;

export const NAMES: Record<Kind, string> = {
  turn: "Turning", face: "Facing", thread: "Threading", taper: "Taper", chamfer: "Chamfer", groove: "Grooving", part: "Parting off",
};
const DEFAULTS: Record<Kind, Inputs> = {
  turn: { d1: 24, len: 40, allow: 0.2, springs: 0, chamfer: 0, measure: true },
  face: { amount: 1, allow: 0.1, inner: 0 },
  thread: { pitch: 1.75, label: "M12", len: 20, hand: "rh", starts: 1, depth: null, cuts: null, springs: 1, flank: true },
  taper: { small: 20, large: 30, len: 30, allow: 0.2, measure: true },
  chamfer: { size: 1, angle: 45, at: 0 },
  groove: { d1: 24, at: -10, width: 3, peck: 1, dwell: 2 },
  part: { d1: 0, at: -20, peck: 2, slowBelow: 8, slowFeed: 0.03, centre: false },
};
const CUTTING = ["rpm", "feed", "finish", "doc"]; // suggested, and remembered for tool, material and operation

export const kind = kept<Kind>("superdro_cycle_kind", "turn");
export const material = kept<Material>("superdro_material", "steel");
export const chuckRpm = kept<number | null>("superdro_chuck_rpm", null); // null: only the machine's limit
const inputs = kept<Partial<Record<Kind, Inputs>>>("superdro_cycle_inputs", {});

/** Changed cutting values. The speed is kept in m/min, so that it stays right for another diameter. */
interface Remembered { speed?: number; feed?: number; finish?: number; doc?: number }
const remembered = kept<Record<string, Remembered>>("superdro_cutting", {});
const cuttingKey = computed(() => `${activeTool.value ?? "none"}:${material.value}:${kind.value}`);
export const changed = computed(() => Object.keys(remembered.value[cuttingKey.value] ?? {}).length > 0);

const number = (key: string, otherwise: number) => Number(params.value[key] ?? otherwise) || otherwise;
export const machine = computed<Machine>(() => ({
  xMotor: params.value.x_motor === true || params.value.x_motor === 1,
  zAccel: number("z_accel_mm_s2", 100), zMax: number("z_max_speed_mm_s", 50),
  xAccel: number("x_accel_mm_s2", 100), xMax: number("x_max_speed_mm_s", 20),
  maxRpm: Math.min(number("spindle_max_rpm", 3500), chuckRpm.value ?? Infinity),
  compound: number("thread_compound_angle", 29.5), jaws: work.value.len,
}));

const toolNow = computed(() => tools.value.find((t) => t.number === activeTool.value));

export const op = computed<Operation>(() => {
  const k = kind.value, tool = toolNow.value, m = machine.value, d0 = work.value.d;
  const own: Inputs = { ...DEFAULTS[k], ...inputs.value[k] };
  const type: ToolKind = tool?.type ?? "hss";
  if (k === "thread") {
    own.depth ??= threadDepth(Number(own.pitch), "external");
    own.cuts ??= suggestPasses(Number(own.depth));
  }
  const lead = k === "thread" ? Number(own.pitch) * Number(own.starts) : 0;
  const { speed, ...mine } = remembered.value[cuttingKey.value] ?? {};
  const values = { ...suggest(k, material.value, type, d0, m, lead), ...mine };
  if (speed) values.rpm = Math.max(1, Math.round((1000 * speed) / (Math.PI * d0)));
  return {
    kind: k, clear: 1, nose: tool?.nose ?? (type === "carbide" ? 0.4 : 0.2), tip: 3, corner: "left", ...values, ...own, d0,
    ...(tool?.width ? { tip: tool.width } : {}), ...(tool?.corner ? { corner: tool.corner } : {}), // the tool in use knows best
  } as unknown as Operation;
});
const draft = computed(() => plan(op.value, machine.value));

// ---- In the controller ----

/** The cycle last checked. Kept, so that a page that is loaded again still knows what runs. */
export const loaded = kept<{ id: number; plan: Plan } | null>("superdro_loaded", null);
export const checking = signal(false);
export const refusal = signal<string | null>(null);

export const cyc = computed(() => (inCycle(phase.value) ? last.value?.cyc ?? null : null));
/** The plan on the screen: the one in the controller while there is one. */
export const shown = computed<Plan | null>(() => {
  if (!cyc.value) return finished.value ? loaded.value!.plan : draft.value;
  return loaded.value?.id === cyc.value.id ? loaded.value.plan : null; // null: another screen has loaded it
});
export const block = computed(() => cyc.value?.blk ?? (finished.value ? Infinity : 0));
export const passNow = computed(() => (shown.value ? passAt(shown.value, block.value) : 0));
export const finished = computed(() => phase.value === "idle" && !!loaded.value && last.value?.cyc_done === loaded.value.id);

/** Something changed: what the controller has checked is no longer what the screen shows. */
export function touch() {
  refusal.value = null;
  loaded.value = null;
  if (phase.peek() === "ready") send({ cmd: "cycle_stop" });
}

export function set(key: string, value: unknown) {
  touch();
  const k = kind.peek();
  if (key === "d0") work.value = { ...work.peek(), d: Number(value) };
  else if (key === "maxRpm") chuckRpm.value = Number(value);
  else if (CUTTING.includes(key)) {
    const more = key === "rpm" ? { speed: (Math.PI * op.peek().d0 * Number(value)) / 1000 } : { [key]: Number(value) };
    remembered.value = { ...remembered.peek(), [cuttingKey.peek()]: { ...remembered.peek()[cuttingKey.peek()], ...more } };
  } else if (toolNow.peek() && (key === "tip" || key === "corner")) {
    const more = key === "tip" ? { width: Number(value) } : { corner: value as "left" | "right" };
    tools.value = tools.peek().map((t) => (t.number === activeTool.peek() ? { ...t, ...more } : t));
  } else inputs.value = { ...inputs.peek(), [k]: { ...inputs.peek()[k], [key]: value } };
}
export function choose(k: Kind) { touch(); kind.value = k; }
export function chooseMaterial(m: Material) { touch(); material.value = m; }
export function useSuggestion() {
  touch();
  const { [cuttingKey.peek()]: _, ...rest } = remembered.peek();
  remembered.value = rest;
}

const WINDOW = 4; // blocks on their way at once

/** Load the operation into the controller and let it check everything. */
export async function check(): Promise<boolean> {
  const p = draft.peek();
  if (checking.peek() || p.problems.length) return false;
  checking.value = true;
  refusal.value = null;
  loaded.value = null;
  const id = 1 + (Date.now() % 9_999_999);
  try {
    let a = await ask({ cmd: "cycle_begin", id, n: p.blocks.length, box: p.box, stock: p.stock, pitch: p.pitch, dir: p.hand, starts: p.starts });
    for (let i = 0; a.ok && i < p.blocks.length; i += WINDOW) {
      const all = await Promise.all(p.blocks.slice(i, i + WINDOW).map((b, j) => ask({ cmd: "cycle_add", i: i + j, b })));
      a = all.find((x) => !x.ok) ?? a;
    }
    if (a.ok) a = await ask({ cmd: "cycle_pause", on: 1 });
    if (a.ok) {
      loaded.value = { id, plan: p }; // before the controller can say that it is ready
      a = await ask({ cmd: "cycle_check", rpm: p.rpm });
    }
    if (a.ok) return true;
    loaded.value = null;
    const where = a.i !== undefined && a.i >= 0 && a.ack === "cycle_check" ? `${p.passes[passAt(p, a.i)]?.name ?? "Start"}, move ${a.i + 1}: ` : "";
    refusal.value = `${where}${say(a.err ?? "no answer from the controller")}.`;
    record(`Cycle refused: ${refusal.value}`, true);
    return false;
  } finally {
    checking.value = false;
  }
}

export const startCycle = () => send({ cmd: "cycle_start", ...(loaded.peek() ? { id: loaded.peek()!.id } : {}) });

// ---- What has been made ----

export interface SavedOperation {
  v: 1; side: "outside"; id: number; date: string; pinned: boolean; done: boolean;
  kind: Kind; inputs: Inputs; material: Material; tool: number | null; d0: number; cutting: Remembered;
}
export const saved = kept<SavedOperation[]>("superdro_operations", []);
const KEEP = 50;

export function keepNewest(list: SavedOperation[], n = KEEP): SavedOperation[] {
  let free = 0;
  return list.filter((o) => o.pinned || ++free <= n);
}

/** The operation in a few words, in the unit on display. */
export function describe(o: Operation): string {
  const n = (mm: number) => short(length(mm, unit.value), unit.value === "in" ? 3 : 2);
  switch (o.kind) {
    case "turn": return `Ø ${n(o.d0)} to ${n(o.d1)} × ${n(o.len)}`;
    case "face": return `Ø ${n(o.d0)}, ${n(o.amount)} off`;
    case "thread": return `${o.label ?? `Ø ${n(o.d0)}`} × ${n(o.pitch)} × ${n(o.len)}`;
    case "taper": return `Ø ${n(o.small)} to ${n(o.large)} × ${n(o.len)}`;
    case "chamfer": return `${n(o.size)} × ${short(o.angle)}°, Ø ${n(o.d0)}`;
    case "groove": return `${n(o.width)} wide to Ø ${n(o.d1)} at ${n(o.at)}`;
    case "part": return `Ø ${n(o.d0)} at ${n(o.at)}`;
  }
}

export function save(done: boolean, o: Operation = op.peek(), id = Date.now()) {
  if (saved.peek().some((s) => s.id === id)) return;
  const keys = [...Object.keys(DEFAULTS[o.kind]), "clear", ...(o.kind === "groove" || o.kind === "part" ? ["tip", "corner"] : [])];
  const entry: SavedOperation = {
    v: 1, side: "outside", id, date: new Date().toISOString(), pinned: !done, done,
    kind: o.kind, inputs: Object.fromEntries(keys.map((k) => [k, (o as unknown as Inputs)[k]])), material: material.peek(),
    tool: activeTool.peek(), d0: o.d0,
    cutting: { speed: (Math.PI * o.d0 * o.rpm) / 1000, feed: o.feed, finish: o.finish, doc: o.doc },
  };
  saved.value = keepNewest([entry, ...saved.peek()]);
}

export const savedName = (s: SavedOperation) => `${NAMES[s.kind]} ${describe({ ...s.inputs, kind: s.kind, d0: s.d0 } as unknown as Operation)}`;

/** Fill the form with a saved operation. It still has to be checked. The tool stays the one in use. */
export function open(s: SavedOperation) {
  touch();
  kind.value = s.kind;
  material.value = s.material in MATERIALS ? s.material : "steel";
  work.value = { ...work.peek(), d: s.d0 };
  inputs.value = { ...inputs.peek(), [s.kind]: s.inputs };
  remembered.value = { ...remembered.peek(), [cuttingKey.peek()]: s.cutting };
}

const ALIVE = 500; // ms

export function watch() {
  let first = true;
  effect(() => { // changed elsewhere
    void work.value; void activeTool.value; void tools.value;
    if (!first) touch();
    first = false;
  });
  // The controller holds when it does not hear from the screen
  setInterval(() => { if (inCycle(phase.peek())) send({ cmd: "alive" }); }, ALIVE);
  effect(() => {
    if (!finished.value) return;
    const l = loaded.peek()!;
    if (!saved.peek().some((s) => s.id === l.id)) {
      save(true, l.plan.op, l.id);
      record(`Done: ${NAMES[l.plan.op.kind]} ${describe(l.plan.op)}`);
    }
  });
}

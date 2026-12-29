// What the operator has set up. Kept in this browser or tablet.

import { computed, effect, signal, type Signal } from "@preact/signals";
import { last, params, phase, record, send, status } from "./link";
import { faultText, type AxisName, type Hand, type Phase } from "./machine";
import { samePitch, schedule, SIZES, suggestPasses, threadDepth, type Form, type Grade, type Series } from "./threads";
import type { Unit, View } from "./units";

export function kept<T>(key: string, initial: T): Signal<T> {
  let value = initial;
  try {
    const text = localStorage.getItem(key);
    if (text !== null) value = JSON.parse(text);
  } catch { /* unreadable: start afresh */ }
  const s = signal(value);
  effect(() => {
    const text = JSON.stringify(s.value);
    try { localStorage.setItem(key, text); } catch { /* storage is off */ }
  });
  return s;
}

export type Job = "turn" | "thread" | "feed" | "cycle";

export const view = kept<"run" | "panel">("superdro_view", "run");
export const job = kept<Job>("superdro_job", "turn");
export const unit = kept<Unit>("superdro_unit", "mm");
export const diameter = kept("superdro_diameter", true);
export const reading = computed<View>(() => ({ unit: unit.value, diameter: diameter.value }));

/** The workpiece in the picture: a diameter and the length out of the chuck, mm. */
export const work = kept("superdro_work", { d: 30, len: 60 });

export interface Feed { um: number; axes: 1 | 2 | 3; away: boolean }
export const feed = kept<Feed>("superdro_feed", { um: 100, axes: 1, away: false });

// ---- Thread ----

export interface ThreadSetup {
  series: Series;
  grade: Grade;
  label: string | null; // of the size chosen, null for a pitch typed in
  form: Form;
  depth: number | null; // null: worked out from the pitch
  cuts: number | null;
  springs: number;
}
export const setup = kept<ThreadSetup>("superdro_thread",
  { series: "metric", grade: "coarse", label: null, form: "external", depth: null, cuts: null, springs: 1 });

/** Pitch and hand come from the controller, so the screen shows what ENGAGE will cut. */
export const pitch = computed(() => last.value?.pitch ?? 0);
export const hand = computed<Hand>(() => last.value?.dir ?? "rh");
export const compound = computed(() => Number(params.value.thread_compound_angle ?? 29.5));

export const depth = computed(() => setup.value.depth ?? threadDepth(pitch.value, setup.value.form));
export const cuts = computed(() => setup.value.cuts ?? suggestPasses(depth.value));
export const passes = computed(() =>
  pitch.value > 0 ? schedule(depth.value, cuts.value, setup.value.springs, compound.value) : []);

export const threadName = computed(() => {
  const { series, grade, label } = setup.value;
  const size = SIZES[series][grade].find((s) => s.label === label && samePitch(s.pitch, pitch.value));
  return size?.label ?? null; // the controller may have another pitch by now
});

export const pass = kept("superdro_pass", 1);

/** A pass is done when the slide has cut and was then stopped by the operator, not by an alarm. */
export function countPass(before: Phase, now: Phase, wasThread: boolean, n: number, total: number): number {
  return wasThread && (before === "thread" || before === "held") && now === "idle" ? Math.min(n + 1, Math.max(total, 1)) : n;
}

let before: Phase = "offline";
let threading = false;
const NAMES: Partial<Record<Phase, string>> = {
  armed: "Thread armed", thread: "Threading", feed: "Power feed", held: "Feed hold", fault: "Alarm", estop: "E-stop", idle: "Stopped",
  ready: "Cycle checked", paused: "Cycle on hold",
};

export function follow() {
  effect(() => {
    const now = phase.value;
    if (now === before) return;
    if (now === "thread") threading = true;
    pass.value = countPass(before, now, threading, pass.peek(), passes.peek().length);
    if (now !== "thread" && now !== "held") threading = false;
    const name = NAMES[now], alarm = now === "fault" || now === "estop";
    if (name && before !== "offline" && before !== "jog")
      record(now === "fault" ? `${name}: ${faultText(status.peek()?.els_fault)}` : name, alarm);
    before = now;
  });
}

export function chooseThread(p: number, more: Partial<ThreadSetup>) {
  if (!send({ cmd: "set_pitch", pitch: Number(p.toFixed(5)), dir: hand.peek() })) return;
  setup.value = { ...setup.peek(), depth: null, cuts: null, label: null, ...more };
  pass.value = 1;
}

// ---- Saved positions and tools ----

export interface Saved { label: string; x: number; z: number }
export interface Tool {
  number: number; label: string; xOffset: number; zOffset: number;
  type?: "hss" | "carbide"; nose?: number; // radius, mm
  width?: number; corner?: "left" | "right"; // of a grooving tool; the corner that Z was set with
}

export const positions = kept<Saved[]>("superdro_positions", []);
export const tools = kept<Tool[]>("superdro_tools", []);
export const activeTool = kept<number | null>("superdro_active_tool", null);

/** Selecting a tool moves the readout by the difference between the two offsets. */
export function selectTool(n: number) {
  const s = status.peek();
  const next = tools.peek().find((t) => t.number === n);
  if (!s || !next || n === activeTool.peek()) return;
  const old = tools.peek().find((t) => t.number === activeTool.peek());
  const shift = (axis: AxisName, by: number) => by !== 0 && send({ cmd: "preset", axis, value: s.pos[axis] - by });
  shift("x", next.xOffset - (old?.xOffset ?? 0));
  shift("z", next.zOffset - (old?.zOffset ?? 0));
  activeTool.value = n;
}

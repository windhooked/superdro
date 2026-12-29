// Turning cycles on the screen: setting one up, the saved operations and the running view.

import { signal } from "@preact/signals";
import { changed, check, checking, choose, chooseMaterial, cyc, describe, finished, kind, loaded, machine, material, NAMES, op, open, passNow, refusal, save, saved, savedName, set, shown, touch, useSuggestion } from "./cycles";
import { MATERIALS, type Material } from "./cutting";
import { Cutaway, type Label } from "./Cutaway";
import { setPosition, workSheet, homing, zero } from "./dialogs";
import { dims } from "./dims";
import { KindIcon } from "./KindIcon";
import { words } from "./Actions";
import { last, phase, send } from "./link";
import { inCycle, type CycleStatus } from "./machine";
import { askNumber } from "./Pad";
import { byHand, taperAngle, type Kind, type Operation, type Plan } from "./plan";
import { Choice, Sheet } from "./Sheet";
import { reading, unit, work } from "./store";
import { pitchText, samePitch, SIZES, type Grade, type Series } from "./threads";
import { IN, length, lengthText, positionText, short, toDisplay, toMachine } from "./units";

export const cycleSheet = signal<null | "saved" | "size" | "material">(null);

type Any = Record<string, number & string & boolean>;

// ---- Words ----

/** A diameter or radius from a radius, as the readout shows it. */
export const xText = (radius: number) =>
  `${reading.value.diameter ? "Ø" : "R"} ${toDisplay("x", radius, reading.value).toFixed(unit.value === "in" ? 4 : 3)}`;
const zText = (mm: number) => `Z ${lengthText(mm, unit.value).replace("-", "\u2212")}`;
/** Across the diameter when the readout is. */
const xToGo = (radius: number) => `${Math.abs(toDisplay("x", radius, reading.value)).toFixed(unit.value === "in" ? 4 : 3)} ${unit.value} to go`;
const toGo = (mm: number) => `${lengthText(Math.abs(mm), unit.value)} ${unit.value} to go`;

const WHY: Record<CycleStatus["why"], string> = {
  none: "", operator: "Resume goes on from here.",
  screen: "The controller did not hear from the screen.",
  spindle: "The spindle stopped or changed its speed.",
  position: "The scale and the motor disagree about the position.",
  x_moved: "X has moved toward the workpiece. Turn it back.",
};

/** What the operator is asked to dial: the distance left, and whether it is close enough. */
export function dialling(plan: Plan | null, c: CycleStatus | null, x: number): { ok: boolean; left: number; deep: boolean; to: number } | null {
  const b = plan && c ? plan.blocks[c.blk] : null;
  if (!b || (b[0] !== "x" && b[0] !== "k")) return null;
  const to = b[1] / 1000, left = x - to;
  if (b[0] === "k") return { ok: left >= 0, left: Math.min(0, left), deep: false, to };
  const tol = b[2] / 1000 + 1e-6;
  return { ok: Math.abs(left) <= tol, left, deep: left < -tol, to };
}

/** How deep the next pass goes, in words. */
function nextPass(plan: Plan): string {
  const next = plan.passes[passNow.value + 1];
  if (!next) return "Press start to finish.";
  const blocks = plan.blocks.slice(next.from, plan.passes[passNow.value + 2]?.from);
  const x = blocks.find((b) => b[0] === "c" || b[0] === "x" || (b[0] === "r" && b[1] === "x"));
  const at = x ? (x[0] === "r" ? x[2] : x[1]) : null;
  return `Next: ${next.name.toLowerCase()}${typeof at === "number" && plan.op.kind !== "face" ? ` at ${xText(at / 1000)}` : ""}.`;
}

const speedRange = (p: Plan) => `${p.rpm[0]} to ${p.rpm[1]} rpm`;
export const speedOk = (p: Plan, rpm: number) => rpm >= p.rpm[0] * 0.95 && rpm <= p.rpm[1] * 1.05;

export function cycleWords(): { title: string; detail: string } {
  const p = phase.value, plan = shown.value, c = cyc.value, s = last.value;
  if (!inCycle(p)) {
    if (finished.value) return { title: "Done", detail: `${NAMES[plan!.op.kind]} ${describe(plan!.op)} is saved.` };
    if (checking.value) return { title: "Checking", detail: "The controller checks every move." };
    if (refusal.value) return { title: "Refused", detail: refusal.value };
    const bad = plan?.problems[0];
    return bad ? { title: NAMES[kind.value], detail: bad.text } : { title: NAMES[kind.value], detail: describe(op.value) };
  }
  if (!plan || !c || !s) return { title: "Cycle", detail: "It was loaded from another screen." };
  const pass = plan.passes[passNow.value]?.name ?? "";
  const n = `Pass ${passNow.value + 1} of ${plan.passes.length}`;
  if (p === "ready") return { title: "Checked", detail: speedOk(plan, s.rpm) ? "Press start. The tool moves clear first." : `Run the spindle forward at ${speedRange(plan)}, then press start.` };
  if (p === "stopping") return { title: "Stopping", detail: "The tool moves clear." };
  if (p === "paused") {
    const off = c.why === "position" && c.off ? ` X ${short(c.off[0] / 1000)}, Z ${short(c.off[1] / 1000)} mm. Resume goes on from what the scale says.` : "";
    const redo = c.why === "operator" && plan.op.kind === "thread" && machine.value.xMotor ? "Resume cuts this pass again." : WHY[c.why];
    return { title: "On hold", detail: redo + off + (c.why === "spindle" ? ` It should turn at ${speedRange(plan)}.` : "") };
  }
  if (p === "wait") {
    const d = dialling(plan, c, s.pos.x);
    switch (c.wait) {
      case "dial":
        if (!d) break;
        if (plan.op.kind === "face") return { title: "Feed X to the centre", detail: d.ok ? "There. Press start." : xToGo(d.left) };
        return { title: `Dial X to ${xText(d.to)}`, detail: d.ok ? "There. Press start." : d.deep ? "Too deep. Turn back past it and come in again." : xToGo(d.left) };
      case "clear":
        if (!d) break;
        return { title: "Move the tool clear", detail: d.ok ? "Clear. Press start." : `To ${xText(d.to)} or more, ${xToGo(d.left)}` };
      case "measure": return { title: "Measure", detail: nextPass(plan) };
      case "part": return { title: "Ready to part off", detail: "The last 2 mm come next. Make sure the part is caught." };
    }
    return { title: `${pass} pass done`, detail: nextPass(plan) };
  }
  const b = plan.blocks[c.blk];
  const cutting = b && (b[0] === "c" || b[0] === "t");
  const end = !cutting ? 0 : b[0] === "t" ? b[1] / 1000 : b[2] / 1000;
  const along = cutting && b[0] === "c" && Math.abs(end - s.pos.z) < 0.02;
  return { title: `${n}, ${pass.toLowerCase()}`,
    detail: !cutting ? (b?.[0] === "d" ? "Turning at the bottom" : "Moving") : along ? `To ${xText((b as number[])[1] / 1000)}, ${xToGo(s.pos.x - (b as number[])[1] / 1000)}` : `To ${zText(end)}, ${toGo(s.pos.z - end)}` };
}

// ---- Setting up ----

type Type = "dia" | "len" | "z" | "feed" | "deg" | "count" | "rpm" | "yes";
interface Field { key: string; label: string; type: Type; max?: number; hint?: string; motor?: boolean; zero?: boolean;
  tag?: string } // its name on the picture, if the label is too long
const D0: Field = { key: "d0", label: "Diameter now", type: "dia", tag: "Now" };
const DOC: Field = { key: "doc", label: "Depth of cut", type: "len", hint: "Per side, at most" };
const ALLOW: Field = { key: "allow", label: "Left for finishing", type: "len", hint: "Per side", zero: true };
const FINISH: Field = { key: "finish", label: "Finishing feed", type: "feed" };
const MEASURE: Field = { key: "measure", label: "Stop to measure before finishing", type: "yes" };
const TOOL: Field[] = [{ key: "peck", label: "Lift the tool every", type: "len" }, { key: "tip", label: "Tool width", type: "len" }];

export const FIELDS: Record<Kind, Field[]> = {
  turn: [D0, { key: "d1", label: "Turn to", type: "dia" }, { key: "len", label: "Length", type: "len" }, DOC, ALLOW, FINISH,
    { key: "springs", label: "Spring passes", type: "count", max: 5, zero: true }, { key: "chamfer", label: "Break the edge", type: "len", motor: true, zero: true, hint: "0: leave it sharp" }, MEASURE],
  face: [D0, { key: "amount", label: "Take off", type: "len" }, { key: "inner", label: "In to", type: "dia", zero: true, hint: "0: past the centre" }, DOC, ALLOW, FINISH],
  thread: [{ ...D0, label: "Outside", tag: "Outside" }, { key: "len", label: "Length", type: "len" }, { key: "depth", label: "Depth", type: "len", hint: "Per side" },
    { key: "cuts", label: "Cuts", type: "count", max: 50 }, { key: "springs", label: "Spring passes", type: "count", max: 5, zero: true },
    { key: "starts", label: "Starts", type: "count", max: 8 }],
  taper: [D0, { key: "small", label: "Small end, at the front", type: "dia", tag: "Small end" }, { key: "large", label: "Large end", type: "dia" },
    { key: "len", label: "Length", type: "len" }, DOC, ALLOW, FINISH, MEASURE],
  chamfer: [D0, { key: "size", label: "Size along Z", type: "len", tag: "Size" }, { key: "angle", label: "Angle from the axis", type: "deg", tag: "Angle" },
    { key: "at", label: "Edge is at Z", type: "z", tag: "Edge at" }, DOC, FINISH],
  groove: [D0, { key: "d1", label: "Bottom", type: "dia", zero: true }, { key: "at", label: "Right side is at Z", type: "z", tag: "Right side" }, { key: "width", label: "Groove width", type: "len", tag: "Width" },
    ...TOOL, { key: "dwell", label: "Turns at the bottom", type: "count", max: 20, zero: true }],
  part: [D0, { key: "at", label: "Face of the part at Z", type: "z", tag: "Face at" }, { key: "d1", label: "In to", type: "dia", zero: true, hint: "0, or the bore" }, ...TOOL,
    { key: "slowBelow", label: "Slow feed below", type: "dia", zero: true }, { key: "slowFeed", label: "Slow feed", type: "feed" }],
};
const ENDS: Field[] = [{ key: "rpm", label: "Spindle", type: "rpm" }, { key: "feed", label: "Feed", type: "feed" }, { key: "clear", label: "Clearance", type: "len" }];
/** A thread's feed is its pitch. */
export const fieldsOf = (k: Kind) => [...FIELDS[k], ...ENDS.filter((f) => k !== "thread" || f.key !== "feed")];

type Numeric = Exclude<Type, "yes">;
const suffixOf = (t: Numeric) => t === "rpm" ? "rpm" : t === "deg" ? "°" : t === "count" ? "" : t === "feed" ? `${unit.value}/rev` : unit.value;
const plainNumber = (t: Numeric) => t === "count" || t === "rpm" || t === "deg";
/** The number of a field as the operator reads it. */
function numberText(t: Numeric, mm: number): string {
  const u = unit.value;
  return short(t === "dia" ? toDisplay("x", mm / 2, reading.value) : plainNumber(t) ? mm : length(mm, u), u === "in" || t === "feed" ? 4 : 3);
}
const across = () => (reading.value.diameter ? "Ø " : "R ");

/** What a dimension in the drawing says: the same as its field, without the unit. */
export function dimText(o: Operation, key: string): string {
  if (key === "angle" && o.kind === "taper") return `${short(taperAngle(o.small, o.large, o.len), 2)}°`;
  const f = fieldsOf(o.kind).find((q) => q.key === key), value = Number((o as unknown as Any)[key]);
  if (!f || f.type === "yes") return "";
  return `${f.type === "dia" ? across() : ""}${numberText(f.type, value)}${f.type === "deg" ? "°" : ""}`;
}

const label = (plan: Plan) => (key: string): Label => {
  const f = fieldsOf(plan.op.kind).find((q) => q.key === key), full = f?.label ?? "Angle per side";
  return { name: f?.tag ?? full, value: dimText(plan.op, key), full };
};
/** For the number pad, when the number is somewhere on the part. */
function pictureOf(key: string) {
  const plan = shown.peek();
  return plan && dims(plan.op).some((d) => d.key === key) ? <Cutaway plan={plan} len={work.peek().len} hot={key} label={label(plan)} /> : undefined;
}

/** Ask for a number of the operation, from the list or from the picture. */
function change(key: string) {
  const o = op.peek(), f = fieldsOf(o.kind).find((q) => q.key === key), u = unit.peek(), v = reading.peek();
  if (o.kind === "taper" && key === "angle") return askNumber({
    title: "Angle per side", unit: "°", now: short(taperAngle(o.small, o.large, o.len)), min: 0, max: 80, picture: pictureOf(key),
    hint: "Changes the large end", done: (n) => set("large", o.small + 2 * o.len * Math.tan((n * Math.PI) / 180)),
  });
  if (!f || f.type === "yes") return;
  const t = f.type;
  askNumber({
    title: f.label, unit: suffixOf(t) || undefined, now: numberText(t, Number((o as unknown as Any)[key])), signed: t === "z", whole: t === "count" || t === "rpm",
    hint: f.hint ?? (t === "dia" ? (v.diameter ? "Diameter" : "Radius") : undefined),
    min: t === "z" ? undefined : t === "count" && !f.zero ? 1 : 0, max: f.max, picture: pictureOf(key),
    done: (n) => set(key, t === "dia" ? toMachine("x", n, v) * 2 : plainNumber(t) ? n : u === "in" ? n * IN : n),
  });
}

function FieldKey({ f, o, bad }: { f: Field; o: Operation; bad?: boolean }) {
  const value = (o as unknown as Any)[f.key] as unknown, t = f.type;
  if (t === "yes") return (
    <button class="key chip" role="switch" aria-checked={value === true} aria-pressed={value === true} onClick={() => set(f.key, value !== true)}>
      <span>{f.label}</span><strong>{value ? "Yes" : "No"}</strong></button>
  );
  const suffix = suffixOf(t);
  return (
    <button class="key chip" data-bad={bad} onClick={() => change(f.key)}>
      <span>{f.label}</span><strong>{t === "dia" ? across() : ""}{numberText(t, Number(value))}{suffix === "°" ? "°" : suffix ? ` ${suffix}` : ""}</strong></button>
  );
}

/** The kinds of operation, each with a small drawing: in the form and on the run view. */
export function KindPicker() {
  const motor = machine.value.xMotor;
  return (
    <div class="kinds" role="radiogroup" aria-label="Operation">
      {(Object.keys(NAMES) as Kind[]).map((n) => (
        <button key={n} class="key" role="radio" aria-checked={n === kind.value} aria-label={NAMES[n]} data-needs={!motor && !byHand(n)}
          onClick={() => { if (n !== kind.peek() || finished.peek()) choose(n); }}><KindIcon kind={n} /><span>{NAMES[n]}</span></button>
      ))}
    </div>
  );
}

/** Setting up fills the page; a cycle that runs, or an alarm, brings the lathe back. */
export const settingUp = () => !finished.value && ["idle", "offline", "jog", "busy"].includes(phase.value);

/** Where the tool is, small, and what is wrong with the operation. */
function Strip() {
  const { title, detail } = words(), s = last.value, v = reading.value, live = phase.value !== "offline";
  return (
    <div class="strip" data-live={live}>
      {(["x", "z"] as const).map((a) => {
        const text = s ? positionText(toDisplay(a, s.pos[a], v), v.unit) : "\u2013", name = a.toUpperCase();
        return (
          <div>
            <button class="strip-value" disabled={!live} onClick={() => setPosition(a, text)} aria-label={`${name} ${text} ${v.unit}. Set`}><span>{name}{a === "x" ? (v.diameter ? " Ø" : " R") : ""}</span>{text}</button>
            <button class="key" disabled={!live} aria-label={`Zero ${name}`} onClick={() => zero(a)}>Zero</button>
            {live && typeof s?.[`${a}_mach`] !== "number" && <button class="key key-quiet" data-warn aria-label={`Limits of ${name} off. Set the machine zero`} onClick={() => { homing.value = a; }}>Limits off</button>}
          </div>
        );
      })}
      <div role="status"><strong>{title}</strong><p>{detail}</p></div>
      <p class="rpm"><strong>{live ? Math.round(s?.rpm ?? 0) : "\u2013"}</strong> rpm</p>
    </div>
  );
}

const FIRST = ["rpm", "feed", "doc"]; // what is changed most, at the top

/** No properties: then it is only drawn again when the operation changes, not with every position. */
export function CyclePage() {
  const o = op.value, k = kind.value, plan = shown.value, m = machine.value, a = o as unknown as Any;
  if (!plan) return null;
  const bad = new Set(plan.problems.map((q) => q.field));
  const onPart = new Set(dims(o).filter((d) => !d.quiet).map((d) => d.key));
  const fields = fieldsOf(k).filter((f) => !onPart.has(f.key) && (!f.motor || m.xMotor));
  const place = (f: Field) => (FIRST.includes(f.key) ? FIRST.indexOf(f.key) : FIRST.length);
  fields.sort((x, y) => place(x) - place(y));
  const name = (key?: string) => { const f = fieldsOf(k).find((q) => q.key === key); return f ? `${f.label}: ` : ""; };
  return (
    <div class="cycle-page">
      <Strip />
      <KindPicker />
      <div class="cycle-main">
        <Cutaway plan={plan} len={work.value.len} hot={null} label={label(plan)} pick={change} bad={bad} />
        <section>
          {plan.problems.map((q) => <p role="alert">{name(q.field)}{q.text}</p>)}
          <div class="fields">
            {o.kind === "thread" && <button class="key chip" onClick={() => { cycleSheet.value = "size"; }}><span>Thread</span>
              <strong>{o.label ? `${o.label} × ` : ""}{short(a.pitch)} mm</strong></button>}
            {fields.map((f) => <FieldKey key={f.key} f={f} o={o} bad={bad.has(f.key)} />)}
            <button class="key chip" onClick={() => askNumber({ title: "Highest speed of the chuck", unit: "rpm", whole: true, now: String(m.maxRpm), min: 1, done: (n) => set("maxRpm", n) })}>
              <span>Highest speed</span><strong>{m.maxRpm} rpm</strong></button>
          </div>
          <div class="row">
            {o.kind === "thread" && <Choice label="Hand" value={o.hand} options={[["rh", "Right-hand"], ["lh", "Left-hand"]]} pick={(v) => set("hand", v)} />}
            {o.kind === "thread" && m.xMotor && <Choice label="Infeed" value={o.flank ? 1 : 0} options={[[1, "Along the flank"], [0, "Straight in"]]} pick={(v) => set("flank", v === 1)} />}
            {(o.kind === "groove" || o.kind === "part") && <Choice label="Z was set with the tool's" value={o.corner} options={[["left", "Left corner"], ["right", "Right corner"]]} pick={(v) => set("corner", v)} />}
            {o.kind === "part" && <Choice label="Tailstock centre" value={o.centre ? 1 : 0} options={[[0, "No centre"], [1, "Centre in use"]]} pick={(v) => set("centre", v === 1)} />}
          </div>
          {!plan.problems.length && <p>{plan.passes.length} {plan.passes.length === 1 ? "pass" : "passes"}, spindle at {speedRange(plan)}.{o.kind === "taper" ? ` Included angle ${short(2 * taperAngle(o.small, o.large, o.len), 2)}°.` : ""}</p>}
          {plan.notes.map((t) => <p>{t}</p>)}
          {o.kind === "thread" && !m.xMotor && <p class="quiet">Feed the depth with the cross slide. The controller cannot see the compound slide.</p>}
          <div class="row">
            <p class="quiet">{changed.value ? "You changed the suggested speed, feed or depth. Your values are kept for this tool and material." : "Speed, feed and depth are cautious suggestions for this material and tool."}</p>
            {changed.value && <button class="key key-quiet" onClick={useSuggestion}>Use suggestion</button>}
          </div>
        </section>
      </div>
    </div>
  );
}

function MaterialSheet() {
  const close = () => { cycleSheet.value = null; };
  return (
    <Sheet title="Material" close={close}>
      <div class="materials" role="radiogroup" aria-label="Material">
        {(Object.keys(MATERIALS) as Material[]).map((n) => (
          <button class="key" role="radio" aria-checked={n === material.value} onClick={() => { chooseMaterial(n); close(); }}>{MATERIALS[n].name}</button>
        ))}
      </div>
      <p class="quiet">Speed, feed and depth of cut follow the material and the tool.</p>
    </Sheet>
  );
}

const sizes = signal<{ series: Series; grade: Grade }>({ series: "metric", grade: "coarse" });

function SizeSheet() {
  const { series, grade } = sizes.value, o = op.value;
  const back = () => { cycleSheet.value = null; };
  const pick = (pitch: number, label: string | null) => {
    set("pitch", pitch); set("label", label); set("depth", null); set("cuts", null);
    const d = label && series === "metric" ? Number(label.slice(1)) : label ? inches(label) * IN : 0;
    if (d) set("d0", d);
    back();
  };
  return (
    <Sheet title="Thread size" close={back}>
      <div class="row">
        <Choice<Series> label="Series" value={series} options={[["metric", "Metric"], ["imperial", "Inch"]]} pick={(s) => { sizes.value = { ...sizes.value, series: s }; }} />
        <Choice<Grade> label="Grade" value={grade} options={[["coarse", "Coarse"], ["fine", "Fine"]]} pick={(g) => { sizes.value = { ...sizes.value, grade: g }; }} />
      </div>
      <div class="sizes">
        {SIZES[series][grade].map((s) => (
          <button class="key chip" aria-pressed={o.kind === "thread" && o.label === s.label && samePitch(o.pitch, s.pitch)} onClick={() => pick(s.pitch, s.label)}>
            <strong>{s.label}</strong><span>{pitchText(s.pitch, series)}</span></button>
        ))}
        <button class="key chip" onClick={() => askNumber({ title: series === "metric" ? "Pitch" : "Threads per inch", unit: series === "metric" ? "mm" : "TPI", min: 0,
          done: (n) => { if (n > 0) pick(series === "metric" ? n : IN / n, null); } })}><strong>Other</strong><span>Type a pitch</span></button>
      </div>
      <p class="quiet">This also sets the outside diameter.</p>
    </Sheet>
  );
}

/** "3/4-10" is 0.75 inch. */
export function inches(label: string): number {
  const [a, b] = label.split("-")[0].split("/").map(Number);
  return b ? a / b : a;
}

function SavedSheet() {
  const list = [...saved.value].sort((a, b) => Number(b.pinned) - Number(a.pinned) || b.date.localeCompare(a.date));
  const change = (id: number, more: object) => { saved.value = saved.value.map((s) => (s.id === id ? { ...s, ...more } : s)); };
  return (
    <Sheet title="Saved operations" wide close={() => { cycleSheet.value = null; }}>
      <p class="quiet">{list.length ? "Opening one fills in the numbers. The zero points are not saved: set them for this workpiece, then check." : "An operation is saved here when it finishes."}</p>
      <ul class="saved">
        {list.map((s) => (
          <li key={s.id}>
            <button class="key chip" onClick={() => { open(s); cycleSheet.value = null; }}>
              <strong>{savedName(s)}</strong><span>{MATERIALS[s.material]?.name}{s.tool ? `, T${s.tool}` : ""}, {new Date(s.date).toLocaleDateString()}{s.done ? "" : ", not made yet"}</span></button>
            <button class="key key-quiet" aria-pressed={s.pinned} onClick={() => change(s.id, { pinned: !s.pinned })}>{s.pinned ? "Unpin" : "Pin"}</button>
            <button class="key key-quiet" onClick={() => { saved.value = saved.value.filter((q) => q.id !== s.id); }}>Delete</button>
          </li>
        ))}
      </ul>
    </Sheet>
  );
}

/** Never over a loaded cycle: it can be started with the machine's button, and Stop has to be in reach. */
export const CycleSheets = () => inCycle(phase.value) ? null :
  cycleSheet.value === "material" ? <MaterialSheet /> : cycleSheet.value === "size" ? <SizeSheet /> : cycleSheet.value === "saved" ? <SavedSheet /> : null;

// ---- The bottom of the run view ----

/** The face just cut becomes Z0. */
function newZero(o: Operation & { kind: "face" }) {
  const s = last.peek();
  if (s && send({ cmd: "preset", axis: "z", value: s.pos.z + o.amount })) touch();
}

export function CycleSetup() {
  const p = phase.value, plan = shown.value, c = cyc.value;
  if (!inCycle(p)) {
    const o = plan?.op ?? op.value, w = work.value, u = unit.value;
    return (
      <>
        {finished.value
          ? <button class="key chip" onClick={touch}><span>Change the numbers</span><strong>{describe(o)}</strong></button>
          : <button class="key chip" onClick={() => { cycleSheet.value = "material"; }}><span>Material</span><strong>{MATERIALS[material.value].name}</strong></button>}
        {!finished.value && <button class="key chip" onClick={() => { workSheet.value = true; }}><span>Workpiece</span><strong>Ø {short(length(w.d, u))} × {short(length(w.len, u))} {u}</strong></button>}
        <button class="key key-quiet" onClick={() => { cycleSheet.value = "saved"; }}>Saved</button>
        {!finished.value && <button class="key key-quiet" onClick={() => save(false)}>Save</button>}
        {finished.value && o.kind === "face" && <button class="key key-quiet" onClick={() => newZero(o)}>Make this face Z0</button>}
      </>
    );
  }
  if (!plan || !c) return null;
  const rpm = last.value?.rpm ?? 0;
  const byDial = plan.blocks.some((b) => b[0] === "x"); // asks before every pass anyway
  const again = p === "wait" && (c.wait === "pass" || c.wait === "measure" || (c.wait === "dial" && passNow.value > 0));
  return (
    <>
      <div class="chip fact"><span>{NAMES[plan.op.kind]}</span><strong>Pass {passNow.value + 1} of {plan.passes.length}</strong></div>
      <div class="chip fact" data-warn={!speedOk(plan, rpm)}><span>Spindle</span><strong>{speedRange(plan)}</strong></div>
      {!byDial && <Choice label="After each pass" value={c.pause ? 1 : 0} options={[[1, "Pause after each pass"], [0, "Run through"]]} pick={(on) => send({ cmd: "cycle_pause", on })} />}
      {again && <button class="key key-quiet" onClick={() => send({ cmd: "cycle_repeat" })}>Repeat pass</button>}
    </>
  );
}

export const canCheck = () => !checking.value && !!shown.value && !shown.value.problems.length;
export const checkNow = () => { void check(); };
export const isLoadedHere = () => !!loaded.value && loaded.value.id === cyc.value?.id;

// The planner: turns an operation into the list of simple moves ("blocks") that the
// controller checks and runs, and that the picture draws. No I/O here.
//
// Lengths in mm. Operations have diameters, blocks have X as a radius in whole um. Z0 is the
// end of the workpiece, the chuck is at negative Z.

import type { Hand } from "./machine";
import { schedule } from "./threads";

export type Block =
  | ["r", "x" | "z", number] // rapid, one axis
  | ["c", number, number, number] // cut to x, z at um per turn
  | ["t", number, number, number] // thread to z, start, X pull-out at the end
  | ["d", number] // dwell, turns
  | ["w", "pass" | "measure" | "part", 0 | 1] // wait; 1: skipped when not pausing
  | ["x", number, number] // X by hand to here, tolerance
  | ["k", number]; // X by hand at least this far out

export type Kind = "turn" | "face" | "thread" | "taper" | "chamfer" | "groove" | "part";

interface Common { rpm: number; feed: number; finish: number; doc: number; clear: number; nose: number }
export interface Turn extends Common { kind: "turn"; d0: number; d1: number; len: number; allow: number; springs: number; chamfer: number; measure: boolean }
export interface Face extends Common { kind: "face"; d0: number; amount: number; allow: number; inner: number }
export interface Thread extends Common {
  kind: "thread"; d0: number; pitch: number; len: number; hand: Hand; starts: number; depth: number; cuts: number; springs: number;
  flank: boolean; label: string | null;
}
export interface Taper extends Common { kind: "taper"; d0: number; small: number; large: number; len: number; allow: number; measure: boolean }
export interface Chamfer extends Common { kind: "chamfer"; d0: number; size: number; angle: number; at: number }
export interface Groove extends Common { kind: "groove"; d0: number; d1: number; at: number; width: number; tip: number; corner: Corner; peck: number; dwell: number }
export interface Part extends Common { kind: "part"; d0: number; d1: number; at: number; tip: number; corner: Corner; peck: number; slowBelow: number; slowFeed: number; centre: boolean }
export type Operation = Turn | Face | Thread | Taper | Chamfer | Groove | Part;
/** The corner of a grooving tool that Z was set with: on the chuck's side or the other. */
export type Corner = "left" | "right";

export interface Machine {
  xMotor: boolean;
  zAccel: number; zMax: number; xAccel: number; xMax: number; // mm/s^2, mm/s
  maxRpm: number;
  compound: number; // degrees
  jaws: number; // length of the workpiece out of the chuck
}

export interface Problem { field?: string; text: string }
export interface PassInfo { name: string; from: number } // index of its first block
export interface Plan {
  op: Operation;
  blocks: Block[];
  passes: PassInfo[];
  box: [number, number, number, number]; // um: x min, x max, z min, z max
  stock: [number, number];
  pitch: number; hand: Hand; starts: number; // of the threads: advance per turn in 0.1 um
  rpm: [number, number]; // the spindle has to stay between these
  problems: Problem[];
  notes: string[];
}

export const MAX_BLOCKS = 256;
const SHOULDER = 0.2; // roughing stops this far before a shoulder
const JAWS = 2; // the tool stays this far from the chuck
const HAND_TOL = 10; // um on the radius
const CLEARING = 0.5; // mm per turn, for moving away from a face
const SPINDLE = [0.85, 1.1]; // how far the spindle may be from the speed asked for

const um = (mm: number) => Math.round(mm * 1000);
const rad = (deg: number) => (deg * Math.PI) / 180;

/** Distance to catch up with the spindle, and to stop, at `lead` mm per turn. */
export const runIn = (lead: number, rpm: number, m: Machine) => (3 * ((lead * rpm) / 60) ** 2) / m.zAccel;
export const runOut = (lead: number, rpm: number, m: Machine) => ((lead * rpm) / 60) ** 2 / (2 * m.zAccel);

/** How far Z goes on while X pulls out of a thread, and Z then stops. */
export function pullOutRoom(lead: number, rpm: number, pull: number, m: Machine): number {
  const top = m.xMax ** 2 / m.xAccel;
  const t = pull < top ? 2 * Math.sqrt(pull / m.xAccel) : pull / m.xMax + m.xMax / m.xAccel;
  return ((lead * rpm) / 60) * (t + 0.02) + runOut(lead, rpm, m);
}

/**
 * Tools are set by touching off in X and Z, so the readout is at a corner that a rounded
 * nose does not have. On a slope of this angle the tool has to go this much deeper (radius).
 */
export const noseShift = (nose: number, deg: number) => nose * (Math.tan(rad(deg)) + 1 - 1 / Math.cos(rad(deg)));

/** The angle per side of a taper. */
export const taperAngle = (small: number, large: number, len: number) => (Math.atan2((large - small) / 2, len) * 180) / Math.PI;

class Path {
  blocks: Block[] = [];
  passes: PassInfo[] = [];
  safe: number;
  constructor(readonly op: Operation, readonly m: Machine) { this.safe = op.d0 / 2 + op.clear; }

  pass(name: string) { this.passes.push({ name, from: this.blocks.length }); }
  z(mm: number) { this.blocks.push(["r", "z", um(mm)]); }
  cut(x: number, z: number, feed: number) { this.blocks.push(["c", um(x), um(z), um(feed)]); }
  wait(what: "pass" | "measure" | "part", skip: boolean) { this.blocks.push(["w", what, skip ? 1 : 0]); }

  /** To a depth, by motor or by hand. */
  depth(x: number, tol = HAND_TOL) { this.blocks.push(this.m.xMotor ? ["r", "x", um(x)] : ["x", um(x), tol]); }
  away() { this.blocks.push(this.m.xMotor ? ["r", "x", um(this.safe)] : ["k", um(this.safe)]); }

  /** With X by hand the operator is asked before every pass anyway. */
  between(last = false) { if (this.m.xMotor || last) this.wait("pass", true); }
}

/** Equal steps, none deeper than asked. */
const steps = (total: number, most: number) => {
  const n = total > 1e-6 ? Math.ceil(total / most - 1e-6) : 0;
  return Array.from({ length: n }, (_, i) => (total * (i + 1)) / n);
};

function turn(op: Turn, p: Path) {
  const r0 = op.d0 / 2, r1 = op.d1 / 2, front = op.clear;
  p.away();
  p.z(front);
  const rough = steps(r0 - r1 - op.allow, op.doc);
  for (const [i, d] of rough.entries()) {
    p.pass("Rough");
    p.depth(r0 - d);
    p.cut(r0 - d, -Math.max(op.len - SHOULDER, 0), op.feed);
    p.away();
    p.z(front);
    if (i < rough.length - 1 || !op.measure) p.between();
  }
  if (op.measure && rough.length) p.wait("measure", false);
  for (let i = 0; i <= op.springs; i++) {
    p.pass(i ? "Spring" : "Finish");
    const slope = op.chamfer > 0 && p.m.xMotor;
    if (slope) {
      const shift = noseShift(op.nose, 45);
      p.depth(r1 - op.chamfer - front - shift);
      p.cut(r1, -(op.chamfer + shift), op.finish);
    } else p.depth(r1);
    p.cut(r1, -op.len, op.finish);
    if (p.m.xMotor) p.cut(r0 + Math.min(0.2, op.clear), -op.len, op.finish); // the shoulder
    p.away();
    p.z(front);
    p.between(i === op.springs);
  }
}

function face(op: Face, p: Path) {
  const inner = op.inner / 2 - (op.inner <= 0 ? op.nose : 0);
  const rough = steps(op.amount - op.allow, op.doc);
  const all = [...rough.map((d) => ({ d, name: "Rough", feed: op.feed })),
    { d: op.amount, name: "Finish", feed: op.finish }];
  p.away();
  for (const [i, { d, name, feed }] of all.entries()) {
    p.pass(name);
    p.z(-d);
    if (p.m.xMotor) {
      p.cut(inner, -d, feed);
      p.cut(inner, op.clear, CLEARING);
    } else p.depth(inner, 200); // the operator feeds X
    p.away();
    if (i === all.length - 1) p.z(op.clear);
    p.between(i === all.length - 1);
  }
}

function thread(op: Thread, p: Path, hi: number) {
  const r0 = op.d0 / 2, lead = op.pitch * op.starts, left = op.hand === "lh";
  const flank = op.flank && p.m.xMotor ? Math.tan(rad(p.m.compound)) : 0;
  const deepest = op.depth * flank;
  const from = left ? -op.len : Math.max(runIn(lead, hi, p.m) * 1.05 + deepest, op.clear);
  const to = left ? Math.max(op.clear, runOut(lead, hi, p.m)) : -op.len;
  p.away();
  p.z(from);
  const list = schedule(op.depth, op.cuts, op.springs, 0);
  for (const [i, c] of list.entries()) for (let s = 0; s < op.starts; s++) {
    p.pass(op.starts > 1 ? `${c.spring ? "Spring" : "Thread"}, start ${s + 1}` : c.spring ? "Spring" : "Thread");
    const x = r0 - c.depth;
    const z = from + (left ? 1 : -1) * c.depth * flank; // along the flank of the thread
    if (flank) p.z(z);
    if (left && p.m.xMotor) p.cut(x, z, 0.1); // into the groove, which is behind the front of the workpiece
    else p.depth(x);
    p.blocks.push(["t", um(to), s, p.m.xMotor ? um(p.safe) - um(x) : 0]);
    p.away();
    p.z(from);
    p.between(i === list.length - 1 && s === op.starts - 1);
  }
}

function taper(op: Taper, p: Path) {
  const r0 = op.d0 / 2, small = op.small / 2, large = op.large / 2, front = op.clear;
  const slope = (large - small) / op.len;
  const angle = taperAngle(op.small, op.large, op.len);
  p.away();
  p.z(front);
  const rough = steps(r0 - small - op.allow, op.doc);
  for (const [i, d] of rough.entries()) {
    const x = r0 - d;
    // Up to where the taper is, with the allowance on it
    const end = Math.min((x - op.allow - small) / slope, op.len - (r0 > large + 1e-6 ? SHOULDER : 0));
    if (end <= 0) continue;
    p.pass("Rough");
    p.depth(x);
    p.cut(x, -end, op.feed);
    p.away();
    p.z(front);
    if (i < rough.length - 1 || !op.measure) p.between();
  }
  if (op.measure && p.passes.length) p.wait("measure", false);
  const shift = noseShift(op.nose, angle);
  p.pass("Finish");
  p.depth(small - shift - front * slope);
  if (r0 > large + 1e-6) {
    p.cut(large - shift, -op.len, op.finish);
    p.cut(r0 + Math.min(0.2, op.clear), -op.len, op.finish);
  } else {
    const out = Math.min(0.2, op.clear); // on until the tool leaves the workpiece
    p.cut(large + out, -(op.len + (shift + out) / slope), op.finish);
  }
  p.away();
  p.z(front);
  p.between(true);
}

function chamfer(op: Chamfer, p: Path) {
  const r0 = op.d0 / 2, slope = Math.tan(rad(op.angle)), front = op.at + op.clear;
  const shift = noseShift(op.nose, op.angle), out = Math.min(0.2, op.clear);
  p.away();
  p.z(front);
  const all = steps(op.size, op.doc);
  for (const [i, c] of all.entries()) {
    const last = i === all.length - 1;
    p.pass(last ? "Finish" : "Rough");
    p.depth(r0 - (c + op.clear) * slope - shift);
    p.cut(r0 + out, op.at - c - (shift + out) / slope, last ? op.finish : op.feed);
    p.away();
    p.z(front);
    p.between(last);
  }
}

/** Down to x, lifting the tool now and then to break the chip. */
function plunge(p: Path, from: number, x: number, peck: number, feed: (x: number) => number) {
  const depths = steps(from - x, peck).map((d) => from - d);
  for (const [i, at] of depths.entries()) {
    p.cut(at, NaN, feed(at));
    if (i < depths.length - 1) p.depth(at + Math.min(0.5, peck));
  }
}

function groove(op: Groove, p: Path) {
  const r0 = op.d0 / 2, r1 = op.d1 / 2, corner = op.corner === "left" ? 0 : op.tip;
  const first = op.at - op.tip + corner, last = op.at - op.width + corner; // tool positions
  const wide = first - last > 1e-6;
  const n = wide ? Math.ceil((first - last) / (0.8 * op.tip) - 1e-6) : 0;
  const bottom = wide ? Math.min(r1 + 0.1, r0) : r1;
  p.away();
  for (let i = 0; i <= n; i++) {
    const z = wide ? first + ((last - first) * i) / n : first;
    p.pass(wide ? "Plunge" : "Groove");
    p.z(z);
    plunge(p, r0, bottom, op.peck, () => op.feed);
    if (!wide && op.dwell > 0) p.blocks.push(["d", op.dwell]);
    p.away();
    p.between(!wide);
  }
  if (wide) {
    p.pass("Bottom");
    p.z(first);
    p.cut(r1, first, op.finish);
    p.cut(r1, last, op.finish);
    if (op.dwell > 0) p.blocks.push(["d", op.dwell]);
    p.away();
    p.between(true);
  }
}

function part(op: Part, p: Path) {
  const r0 = op.d0 / 2, r1 = op.d1 > 0 ? op.d1 / 2 : -op.nose;
  const z = op.at - (op.corner === "left" ? op.tip : 0); // the part's face is at `at`
  const pause = Math.min(Math.max(op.d1 / 2 + 1, 1), r0); // before the last 2 mm of diameter
  const feed = (x: number) => (x * 2 < op.slowBelow ? op.slowFeed : op.feed);
  p.away();
  p.pass("Part off");
  p.z(z);
  if (pause < r0) {
    plunge(p, r0, pause, op.peck, feed);
    p.depth(pause + 0.3);
  }
  p.wait("part", false);
  p.pass("Last 2 mm");
  plunge(p, pause, r1, op.peck, feed);
  p.away();
}

/** What is wrong with the numbers themselves. */
function inputProblems(op: Operation, m: Machine): Problem[] {
  const bad: Problem[] = [];
  const need = (ok: boolean, field: string, text: string) => { if (!ok) bad.push({ field, text }); };
  const positive = (o: object, ...keys: string[]) => {
    for (const k of keys) need((o as Record<string, number>)[k] > 0, k, "Must be more than 0.");
  };
  positive(op, "rpm", "feed", "d0", "clear");
  need(op.rpm <= m.maxRpm, "rpm", `The highest speed set for this machine or chuck is ${m.maxRpm} rpm.`);
  if (!m.xMotor && !byHand(op.kind)) bad.push({ text: "This needs a motor on the cross slide. If there is one, turn it on in the settings." });
  switch (op.kind) {
    case "turn":
      positive(op, "d1", "len", "doc", "finish");
      need(op.d1 < op.d0, "d1", "Must be smaller than the diameter now.");
      need(op.allow * 2 <= op.d0 - op.d1 + 1e-9, "allow", "More than there is to remove.");
      need(op.chamfer === 0 || m.xMotor, "chamfer", "Needs a motor on the cross slide.");
      need(op.chamfer * 2 < op.d1 && op.chamfer < op.len, "chamfer", "Too large for this workpiece.");
      break;
    case "face":
      positive(op, "amount", "doc", "finish");
      need(op.inner < op.d0, "inner", "Must be smaller than the outside.");
      need(op.allow < op.amount + 1e-9, "allow", "More than there is to remove.");
      break;
    case "thread":
      positive(op, "pitch", "len", "depth", "cuts", "starts");
      need(op.depth < op.d0 / 2, "depth", "Deeper than the workpiece.");
      break;
    case "taper":
      positive(op, "small", "len", "doc", "finish");
      need(op.large > op.small, "large", "Must be larger than the small end, which is at the free end of the workpiece.");
      need(op.large <= op.d0 + 1e-9, "large", "Larger than the workpiece.");
      break;
    case "chamfer":
      positive(op, "size", "doc", "finish");
      need(op.angle >= 5 && op.angle <= 80, "angle", "Between 5° and 80°.");
      need(op.size * Math.tan(rad(op.angle)) < op.d0 / 2, "size", "Too large for this workpiece.");
      break;
    case "groove":
      positive(op, "width", "tip", "peck", "finish");
      need(op.d1 < op.d0, "d1", "Must be smaller than the outside.");
      need(op.d1 >= 0, "d1", "Must not be negative.");
      need(op.width >= op.tip - 1e-9, "width", "Narrower than the tool.");
      need(op.at <= 0, "at", "Must be on the workpiece: 0 or less.");
      break;
    case "part":
      positive(op, "tip", "peck", "slowFeed");
      need(op.d1 < op.d0 && op.d1 >= 0, "d1", "Must be smaller than the outside.");
      need(op.at < 0, "at", "Must be on the workpiece: less than 0.");
      need(!op.centre, "centre", "Do not part off between centres: the part jams the tool. Take the tailstock away.");
      break;
  }
  return bad;
}

export const byHand = (k: Kind) => k === "turn" || k === "face" || k === "thread";

export function plan(op: Operation, m: Machine): Plan {
  const rpm: [number, number] = [Math.max(1, Math.floor(op.rpm * SPINDLE[0])), Math.min(Math.ceil(op.rpm * SPINDLE[1]), Math.max(m.maxRpm, 1))];
  const lead = op.kind === "thread" ? op.pitch * op.starts : 0;
  const result: Plan = {
    op, blocks: [], passes: [], box: [0, 0, 0, 0], stock: [um(op.d0 / 2), op.kind === "chamfer" ? um(op.at) : 0],
    pitch: Math.round(lead * 10000), hand: op.kind === "thread" ? op.hand : "rh", starts: op.kind === "thread" ? op.starts : 1,
    rpm, problems: inputProblems(op, m), notes: [],
  };
  if (result.problems.length) return result;

  const p = new Path(op, m), hi = rpm[1];
  switch (op.kind) {
    case "turn": turn(op, p); break;
    case "face": face(op, p); break;
    case "thread": thread(op, p, hi); break;
    case "taper": taper(op, p); break;
    case "chamfer": chamfer(op, p); break;
    case "groove": groove(op, p); break;
    case "part": part(op, p); break;
  }

  // Plunges stay at the Z they started from
  let x = 0, z = 0, minX = Infinity, maxX = -Infinity, minZ = Infinity, maxZ = -Infinity;
  const room = um(pullOutRoom(lead, hi, op.clear + (op.kind === "thread" ? op.depth : 0), m) * 1.1 + 0.3);
  for (const b of p.blocks) {
    let end = NaN;
    if (b[0] === "r") { if (b[1] === "x") x = b[2]; else z = b[2]; }
    else if (b[0] === "c") { if (Number.isNaN(b[2])) b[2] = z; x = b[1]; z = b[2]; }
    else if (b[0] === "t") { z = b[1]; if (b[3]) { x += b[3]; end = z + (result.hand === "lh" ? room : -room); } }
    else if (b[0] === "x" || b[0] === "k") x = b[1];
    else continue;
    minX = Math.min(minX, x); maxX = Math.max(maxX, x);
    minZ = Math.min(minZ, z, end || z); maxZ = Math.max(maxZ, z, end || z);
  }
  // The first blocks move from wherever the tool is, so z was not known yet
  result.blocks = p.blocks;
  result.passes = p.passes;
  result.box = [minX, maxX, minZ, maxZ];
  const bad = result.problems;
  if (p.blocks.length > MAX_BLOCKS) bad.push({ text: `Too many moves: ${p.blocks.length} of at most ${MAX_BLOCKS}. Take deeper cuts.` });
  const tip = (op.kind === "groove" || op.kind === "part") && op.corner === "right" ? op.tip : 0;
  if (minZ / 1000 - tip < -(m.jaws - JAWS))
    bad.push({ field: "len" in op ? "len" : "at" in op ? "at" : undefined,
      text: `The tool would come within ${JAWS} mm of the chuck. It goes to Z ${(minZ / 1000 - tip).toFixed(1)}, and the workpiece is ${m.jaws} mm out of the chuck.` });

  if (op.kind === "thread") {
    if ((lead * hi) / 60 > 0.85 * m.zMax) bad.push({ field: "rpm", text: "Z is not fast enough for this pitch and speed." });
    if (op.hand === "lh") result.notes.push(`The thread starts at Z ${(-op.len).toFixed(1)}. It needs a groove there, at least ${(runIn(lead, hi, m) * 1.05).toFixed(1)} mm wide.`);
    else if (!m.xMotor) result.notes.push(`Z slows down over the last ${runOut(lead, hi, m).toFixed(1)} mm. Cut a groove of at least that width there first.`);
    else result.notes.push(`The tool leaves the thread at Z ${(-op.len).toFixed(1)} and stops up to ${pullOutRoom(lead, hi, op.clear + op.depth, m).toFixed(1)} mm later.`);
  }
  if (op.kind === "face" && !m.xMotor) result.notes.push("The controller sets the depth in Z. You feed X to the centre by hand.");
  if (op.kind === "part") result.notes.push("Decide how the part is caught before you start.");
  return result;
}

export interface Move { from: [number, number]; to: [number, number]; kind: "rapid" | "cut" | "thread"; block: number } // [x, z] in mm

/** The path of the tool, from where the plan knows it. */
export function moves(p: Plan): Move[] {
  const list: Move[] = [];
  let x: number | null = null, z: number | null = null;
  p.blocks.forEach((b, block) => {
    const go = (nx: number | null, nz: number | null, kind: Move["kind"]) => {
      if (x !== null && z !== null && nx !== null && nz !== null && (nx !== x || nz !== z))
        list.push({ from: [x / 1000, z / 1000], to: [nx / 1000, nz / 1000], kind, block });
      x = nx; z = nz;
    };
    switch (b[0]) {
      case "r": if (b[1] === "x") go(b[2], z, "rapid"); else go(x, b[2], "rapid"); break;
      case "c": go(b[1], b[2], "cut"); break;
      case "t": go(x, b[1], "thread"); if (b[3]) go(x! + b[3], z, "rapid"); break;
      case "x": go(b[1], z, z !== null && z < 0 ? "cut" : "rapid"); break;
      case "k": go(b[1], z, "rapid"); break;
    }
  });
  return list;
}

export interface Shape { step: number; r: Float64Array } // radius at z = -(i + 0.5) * step

/** The workpiece after the first `done` blocks, as planned. */
export function shape(p: Plan, len: number, done = p.blocks.length, n = 400): Shape {
  const step = len / n, r = new Float64Array(n).fill(p.op.d0 / 2);
  const tool = p.op.kind === "groove" || p.op.kind === "part" ? p.op : null;
  const lower = (zLow: number, zHigh: number, at: (z: number) => number) => {
    for (let i = 0; i < n; i++) {
      const z = -(i + 0.5) * step;
      if (z >= zLow && z <= zHigh) r[i] = Math.min(r[i], Math.max(0, at(z)));
    }
  };
  for (const m of moves(p)) {
    if (m.block >= done) break;
    if (m.kind !== "cut") continue;
    const [x0, z0] = m.from, [x1, z1] = m.to;
    if (tool) {
      const left = tool.corner === "left" ? 0 : -tool.tip;
      lower(Math.min(z0, z1) + left, Math.max(z0, z1) + left + tool.tip, () => Math.max(x0 === x1 ? x0 : 0, x1));
    } else if (Math.abs(z1 - z0) < 1e-9) {
      if (x1 < x0) lower(z1, Infinity, () => x1);
    } else if (z1 < z0) lower(z1, z0, (z) => x0 + ((x1 - x0) * (z - z0)) / (z1 - z0));
  }
  return { step, r };
}

/** Which pass a block belongs to, counted from 0. */
export function passAt(p: Pick<Plan, "passes">, block: number): number {
  let n = 0;
  p.passes.forEach((q, i) => { if (q.from <= block) n = i; });
  return n;
}

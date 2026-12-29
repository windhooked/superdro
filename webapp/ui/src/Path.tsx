// The planned workpiece and tool path of a turning cycle, to scale. The planned shape, not a
// measurement.

import type { Plan } from "./plan";
import { moves, passAt, shape } from "./plan";

type Scale = (mm: number) => number;

/** The outline of the workpiece after the blocks done so far. */
export function outline(plan: Plan, len: number, done: number, X: Scale, Z: Scale): string {
  const { step, r } = shape(plan, len, done);
  const top: string[] = [], bottom: string[] = [];
  for (let i = 0; i < r.length; i++) {
    if (i > 0 && i < r.length - 1 && r[i] === r[i - 1] && r[i] === r[i + 1]) continue;
    const from = Z(-i * step).toFixed(1), to = Z(-(i + 1) * step).toFixed(1);
    top.push(`${from},${X(-r[i]).toFixed(1)} ${to},${X(-r[i]).toFixed(1)}`);
    bottom.unshift(`${to},${X(r[i]).toFixed(1)} ${from},${X(r[i]).toFixed(1)}`);
  }
  return [...top, ...bottom].join(" ");
}

const cache = new Map<"now" | "end", { plan: Plan; key: string; points: string }>();

/** The same, only worked out again when something changed. `scale` stands for X and Z. */
export function outlineOnce(plan: Plan, len: number, done: number, scale: string, X: Scale, Z: Scale, slot: "now" | "end" = "now"): string {
  const key = `${len},${done},${scale}`;
  let hit = cache.get(slot);
  if (hit?.plan !== plan || hit.key !== key) cache.set(slot, (hit = { plan, key, points: outline(plan, len, done, X, Z) }));
  return hit.points;
}

/** What is still to come off, between the workpiece now and as it will be: fill it "evenodd". */
export function removal(plan: Plan, len: number, done: number, scale: string, X: Scale, Z: Scale): string {
  if (!plan.blocks.length || done >= plan.blocks.length) return "";
  const now = outlineOnce(plan, len, done, scale, X, Z), end = outlineOnce(plan, len, Infinity, scale, X, Z, "end");
  return `${now === end ? "" : `M${now}ZM${end}Z`}${threadBand(plan, done, X, Z)}`;
}

/** The depth of a thread that has not been cut yet, on both sides or only the operator's. */
export function threadBand(plan: Plan, done: number, X: Scale, Z: Scale, half = false): string {
  const o = plan.op;
  if (o.kind !== "thread" || !plan.blocks.length || plan.blocks.some((b, i) => b[0] === "t" && i < done)) return "";
  const r = o.d0 / 2, from = Z(-o.len).toFixed(1), to = Z(0).toFixed(1);
  const band = (a: number, b: number) => `M${from},${X(a).toFixed(1)}H${to}V${X(b).toFixed(1)}H${from}Z`;
  return band(r - o.depth, r) + (half ? "" : band(-r, o.depth - r));
}

/** Every pass, with the one that is running now standing out. */
export function PathLines({ plan, block, running, X, Z }: { plan: Plan; block: number; running: boolean; X: Scale; Z: Scale }) {
  const now = passAt(plan, block);
  return (
    <g class="path">
      {moves(plan).map((m) => {
        const pass = passAt(plan, m.block);
        if (running && pass < now) return null;
        return <line key={`${m.block}${m.kind}${m.to[0]}`} data-kind={m.kind} data-now={running && pass === now}
          x1={Z(m.from[1])} y1={X(m.from[0])} x2={Z(m.to[1])} y2={X(m.to[0])} />;
      })}
    </g>
  );
}

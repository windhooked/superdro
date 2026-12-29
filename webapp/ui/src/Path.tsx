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

let cache: { plan: Plan; key: string; points: string } | null = null;

/** The same, only worked out again when something changed. `scale` stands for X and Z. */
export function outlineOnce(plan: Plan, len: number, done: number, scale: string, X: Scale, Z: Scale): string {
  const key = `${len},${done},${scale}`;
  if (cache?.plan !== plan || cache.key !== key) cache = { plan, key, points: outline(plan, len, done, X, Z) };
  return cache.points;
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

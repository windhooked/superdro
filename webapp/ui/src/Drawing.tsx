// The drawings of the operation form: one small one for each kind of operation, and the
// operation itself with its dimensions.

import type { ComponentChildren } from "preact";
import { useId } from "preact/hooks";
import { dims, spread } from "./dims";
import { outline, PathLines, threadBand } from "./Path";
import type { Kind, Plan } from "./plan";

// Workpiece, and what comes off. The chuck is on the left, the centreline at y = 16.
const ICONS: Record<Kind, [string, string]> = {
  turn: ["M2,4H18V10H46V22H18V28H2Z", "M18,4H46V10H18ZM18,22H46V28H18Z"],
  face: ["M2,4H37V28H2Z", "M37,4H46V28H37Z"],
  thread: ["M2,4H14V8H46V24H14V28H2Z", "M18,8L22,24H25L21,8ZM25,8L29,24H32L28,8ZM32,8L36,24H39L35,8ZM39,8L43,24H46L42,8Z"],
  taper: ["M2,4H12L46,11V21L12,28H2Z", "M12,4H46V11ZM12,28H46V21Z"],
  chamfer: ["M2,4H36L46,12V20L36,28H2Z", "M36,4H46V12ZM36,28H46V20Z"],
  groove: ["M2,4H22V11H31V4H46V28H31V21H22V28H2Z", "M22,4H31V11H22ZM22,21H31V28H22Z"],
  part: ["M2,4H25V28H2ZM31,4H46V28H31Z", "M25,4H31V28H25Z"],
};

export function KindIcon({ kind }: { kind: Kind }) {
  return (
    <svg class="kind-icon" viewBox="0 0 48 32" width={48} height={32} aria-hidden="true">
      <path class="stays" d={ICONS[kind][0]} />
      <path class="goes" d={ICONS[kind][1]} />
    </svg>
  );
}

const W = 480, H = 250, PAD = 12, ROW = 23, COLUMN = 14;
const wide = (text: string) => text.length * 8.6;

/** `open`: it goes on outside the drawing at its first end. */
function Arrow({ x1, y1, x2, y2, open }: { x1: number; y1: number; x2: number; y2: number; open?: boolean }) {
  const long = Math.hypot(x2 - x1, y2 - y1), turn = (Math.atan2(y2 - y1, x2 - x1) * 180) / Math.PI;
  const out = long < 20; // no room between: the arrows point in from outside
  const head = (x: number, y: number, to: number) => <path d="M0,0L-8,-3.2V3.2Z" transform={`translate(${x} ${y}) rotate(${to})`} />;
  const ux = long ? (x2 - x1) / long : 0, uy = long ? (y2 - y1) / long : 0, more = out && long ? 15 : 0;
  return (
    <>
      <line x1={x1 - ux * more} y1={y1 - uy * more} x2={x2 + ux * more} y2={y2 + uy * more} />
      {long > 0.5 && <>{!open && head(x1, y1, out ? turn : turn + 180)}{head(x2, y2, out ? turn + 180 : turn)}</>}
    </>
  );
}

/** Half of the workpiece from the side, as large as fits. `hot` is the number that stands out. */
export function Drawing({ plan, len, hot, label }: { plan: Plan; len: number; hot: string | null; label: (key: string) => string }) {
  const id = useId(), o = plan.op, all = dims(o);
  const list = all.filter((d) => !d.quiet || d.key === hot);
  const across = list.filter((d) => d.along === "x"), along = list.filter((d) => d.along === "z");
  // Room for one more than always shows, so that the drawing stays put
  const room = (a: "x" | "z") => all.filter((d) => d.along === a && !d.quiet).length + Number(all.some((d) => d.along === a && d.quiet));
  const labels = Math.max(30, ...all.filter((d) => d.along === "x").map((d) => wide(label(d.key))));

  const [x0, x1, z0, z1] = plan.blocks.length ? plan.box.map((n) => n / 1000) : [0, o.d0 / 2 + 2, -len, 3];
  const ends = all.flatMap((d) => (d.along === "z" && !d.quiet ? [d.from, d.to] : []));
  let left = Math.min(Math.max(-len, Math.min(z0, 0) - 6), ...ends);
  const right = Math.max(z1, 2), bottom = Math.max(x1, o.d0 / 2);
  let top = Math.min(0, x0);
  if (o.kind === "chamfer") { // only the corner: it is small beside the workpiece
    const near = 3 * Math.max(o.size, o.size * Math.tan((o.angle * Math.PI) / 180), 0.5);
    left = Math.max(left, o.at - near);
    top = Math.max(top, o.d0 / 2 - near);
  }
  const w = W - 2 * PAD - 10 - room("x") * COLUMN - labels, h = H - 2 * PAD - room("z") * ROW;
  const k = Math.min(w / (right - left), h / (bottom - top)) || 1;
  const ox = (w - (right - left) * k) / 2, oy = (h - (bottom - top) * k) / 2;
  const Z = (mm: number) => PAD + ox + (mm - left) * k, X = (mm: number) => PAD + oy + (mm - top) * k;
  const column = (i: number) => Z(right) + 10 + i * COLUMN, row = (i: number) => X(bottom) + 16 + i * ROW;
  const text = column(room("x")) + 2;
  const beside = spread(across.map((d) => (d.along !== "x" ? 0 : X(d.from === 0 ? d.to : (d.from + d.to) / 2))), 20, H - 10);
  const band = threadBand(plan, 0, X, Z, true);

  const one = (key: string, shape: ComponentChildren, x: number, y: number, anchor: "start" | "middle" | "end") => {
    const t = label(key), size = wide(t) + 12;
    return (
      <g key={key} class="dim" data-hot={key === hot}>
        <g class="under">{shape}</g>
        <g class="over">{shape}</g>
        <rect x={anchor === "start" ? x - 6 : anchor === "end" ? x - size + 6 : x - size / 2} y={y - 11} width={size} height={22} rx={5} />
        <text x={x} y={y + 6} text-anchor={anchor}>{t}</text>
      </g>
    );
  };
  const drawn = [
    ...across.map((d, i) => {
      if (d.along !== "x") return null;
      const c = column(i), y1 = Math.max(X(d.from), X(top)), y2 = X(d.to), from = d.from === 0 ? y2 : (y1 + y2) / 2;
      return one(d.key, <>
        <line x1={Z(d.at)} x2={c + 4} y1={y2} y2={y2} />
        {d.from !== 0 && <line x1={Z(d.at)} x2={c + 4} y1={y1} y2={y1} />}
        <polyline points={`${c},${from} ${text - 12},${from} ${text - 5},${beside[i]}`} />
        <Arrow x1={c} y1={y1} x2={c} y2={y2} open={d.from < top} />
      </>, text, beside[i], "start");
    }),
    ...along.map((d, i) => {
      if (d.along !== "z") return null;
      const y = row(i), a = Z(Math.min(d.from, d.to)), b = Z(Math.max(d.from, d.to)), size = wide(label(d.key));
      const inside = b - a > size + 30, after = b + size + 26 < W;
      return one(d.key, <>
        <line x1={a} x2={a} y1={X(d.at)} y2={y + 4} />
        <line x1={b} x2={b} y1={X(d.at)} y2={y + 4} />
        <Arrow x1={a} y1={y} x2={b} y2={y} />
      </>, inside ? (a + b) / 2 : after ? b + 22 : a - 22, y, inside ? "middle" : after ? "start" : "end");
    }),
    ...list.map((d) => {
      if (d.along !== "slope") return null;
      const [xa, za] = d.from, [xb, zb] = d.to;
      return one(d.key, <line class="slope" x1={Z(za)} y1={X(xa)} x2={Z(zb)} y2={X(xb)} />, Z((za + zb) / 2) - 12, X((xa + xb) / 2) - 16, "end");
    }),
  ];
  // The one that stands out is on top
  drawn.sort((a, b) => Number(a?.key === hot) - Number(b?.key === hot));

  return (
    <svg class="preview" viewBox={`0 0 ${W} ${H}`} role="img" aria-label="Half of the workpiece with its dimensions and the path of the tool">
      <clipPath id={id}><rect x={Z(left)} y={X(Math.max(0, top))} width={W} height={H} /></clipPath>
      <g clip-path={`url(#${id})`}>
        <polygon class="removed" points={outline({ ...plan, blocks: [] }, len, 0, X, Z)} />
        <polygon class="becomes" points={outline(plan, len, Infinity, X, Z)} />
        {band && <path class="removed" d={band} />}
      </g>
      {top <= 0 && <line class="centre" x1={Z(left)} x2={Z(right)} y1={X(0)} y2={X(0)} />}
      <PathLines plan={plan} block={0} running={false} X={X} Z={Z} />
      {drawn}
    </svg>
  );
}

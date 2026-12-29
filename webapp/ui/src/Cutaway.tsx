// The operation as a part cut open, with its dimensions on it. Tapping a dimension changes it.

import { useSignal } from "@preact/signals";
import type { ComponentChildren } from "preact";
import { useEffect, useMemo, useRef } from "preact/hooks";
import { extent, finished, leftEnd, LEVEL, project, section, surface, UPRIGHT } from "./solid";
import { dims, spread, type Dim } from "./dims";
import { PathLines } from "./Path";
import type { Plan } from "./plan";

const HIGH = 46, COLUMN = 16; // of a label; between the lines of two diameters
const same = (mm: number) => mm;

interface Point { x: number; y: number }

function Arrow({ a, b }: { a: Point; b: Point }) {
  const long = Math.hypot(b.x - a.x, b.y - a.y);
  if (long < 0.5) return null;
  const ux = (b.x - a.x) / long, uy = (b.y - a.y) / long, turn = (Math.atan2(uy, ux) * 180) / Math.PI;
  const out = long < 22, more = out ? 15 : 0; // no room between: the arrows point in from outside
  const head = (p: Point, to: number) => <path d="M0,0L-9,-3.5V3.5Z" transform={`translate(${p.x} ${p.y}) rotate(${to})`} />;
  return (
    <>
      <line x1={a.x - ux * more} y1={a.y - uy * more} x2={b.x + ux * more} y2={b.y + uy * more} />
      {head(a, out ? turn : turn + 180)}{head(b, out ? turn + 180 : turn)}
    </>
  );
}

export interface Label { name: string; value: string; full: string }

/** `hot` stands out. Without `pick` it is only a picture. */
export function Cutaway({ plan, len, hot, label, pick, bad }: {
  plan: Plan; len: number; hot: string | null; label: (key: string) => Label; pick?: (key: string) => void; bad?: Set<string | undefined>;
}) {
  const box = useRef<HTMLDivElement>(null), canvas = useRef<HTMLCanvasElement>(null);
  const size = useSignal({ w: 0, h: 0 });
  useEffect(() => {
    const o = new ResizeObserver(([e]) => { size.value = { w: Math.floor(e.contentRect.width), h: Math.floor(e.contentRect.height) }; });
    o.observe(box.current!);
    return () => o.disconnect();
  }, []);
  const { w, h } = size.value, o = plan.op, R = Math.max(o.d0 / 2, 0.01);

  const alone = !pick && w < 420; // little room beside the number pad: only the number being entered
  const all = dims(o).filter((d) => !alone || d.key === hot).map((d) => (alone ? { ...d, quiet: false } : d));
  const list = all.filter((d) => !d.quiet || d.key === hot);
  const across = list.filter((d) => d.along === "x"), along = list.filter((d) => d.along === "z");
  const often = all.filter((d) => !d.quiet);
  const wide = (key: string) => { const t = label(key); return Math.max(58, 20 + t.value.length * 10, 20 + t.name.length * 6.6); };
  // Lengths go above the part and diameters to its right. One more place in each is kept free for
  // a number that only shows while it is entered, so that the part stays where it is
  const rowsAbove = Math.max(1, often.filter((d) => d.along === "z").length) + Number(!pick && all.some((d) => d.along === "z" && d.quiet));
  const columns = often.filter((d) => d.along === "x").length + Number(!alone);
  const labels = Math.max(alone ? 0 : 58, ...all.filter((d) => d.along === "x").map((d) => wide(d.key)));

  const end = o.kind === "chamfer" ? Math.min(0, o.at) : 0, left = leftEnd(o, len);
  const [bx0, bx1, by0, by1] = extent(left, end, R);
  const above = rowsAbove * (HIGH + 4) + 14, beside = columns * COLUMN + labels + 30;
  const k = Math.max(0.01, Math.min((w - beside - 16) / (bx1 - bx0), (h - above - 12) / (by1 - by0)));
  const ox = 10 + Math.max(0, w - beside - 16 - (bx1 - bx0) * k) / 2 - bx0 * k;
  const oy = above + Math.max(0, h - above - 12 - (by1 - by0) * k) / 2 - by0 * k;
  /** On the upright face of the cut. */
  const at = (z: number, x: number): Point => { const [a, b] = project(z, x, 0); return { x: ox + a * k, y: oy + b * k }; };
  const flat = (m: readonly number[]) => `matrix(${m.map((c) => c * k).join(" ")} ${ox} ${oy})`;

  const key = JSON.stringify([o, left]);
  const part = useMemo(() => finished(o, left), [key]);
  const body = section(part), stock = `M${left},0V${R}H${end}V0Z`;

  useEffect(() => {
    const c = canvas.current;
    if (!c || !w || !h) return;
    const dpr = window.devicePixelRatio || 1, g = c.getContext("2d")!;
    c.width = w * dpr; c.height = h * dpr;
    g.setTransform(k * dpr, 0, 0, k * dpr, ox * dpr, oy * dpr);
    g.lineWidth = 0.8 / k; g.lineJoin = "round";
    for (const q of surface(part, 3)) {
      g.beginPath();
      q.points.forEach(([x, y], i) => (i ? g.lineTo(x, y) : g.moveTo(x, y)));
      g.closePath();
      const v = Math.min(1, q.light);
      g.fillStyle = g.strokeStyle = `rgb(${Math.round(30 + 178 * v)} ${Math.round(42 + 180 * v)} ${Math.round(44 + 176 * v)})`;
      g.fill(); g.stroke(); // the stroke closes the seams
    }
  }, [part, w, h, k, ox, oy]);

  // Diameters: lines beside the free end, past the back of the part
  const corner = at(end, 0).x + R * k * 0.5 + 14;
  const column = (i: number) => corner + i * COLUMN, text = column(Math.max(0, columns - 1)) + 14;
  const slide = (p: Point, x: number): Point => ({ x, y: p.y + ((x - p.x) * UPRIGHT[1]) / UPRIGHT[0] }); // along the axis
  const sides = across.map((d, i) => {
    if (d.along !== "x") return null!;
    const lo = slide(at(d.at, d.from), column(i)), hi = slide(at(d.at, d.to), column(i));
    return { d, lo, hi, from: d.from === 0 ? hi : { x: hi.x, y: (lo.y + hi.y) / 2 } };
  });
  const places = spread(sides.map((s) => s.from.y), HIGH + 4, h - HIGH / 2 - 4).map((y) => Math.max(HIGH / 2 + 4, y));

  const drawn: { d: Dim; lines: ComponentChildren; x: number; y: number; hold: "left" | "middle" | "right" }[] = [];
  sides.forEach(({ d, lo, hi, from }, i) => {
    if (d.along !== "x") return;
    const a = at(d.at, d.from), b = at(d.at, d.to);
    drawn.push({ d, x: text, y: places[i], hold: "left", lines: <>
      <line x1={b.x} y1={b.y} x2={hi.x} y2={hi.y} />
      {d.from !== 0 && <line x1={a.x} y1={a.y} x2={lo.x} y2={lo.y} />}
      <polyline points={`${from.x},${from.y} ${text - 8},${places[i]} ${text},${places[i]}`} />
      <Arrow a={lo} b={hi} />
    </> });
  });
  along.forEach((d, i) => {
    if (d.along !== "z") return;
    const up = (HIGH + 4) * i + HIGH / 2 + 12;
    const lift = (z: number): Point => { const p = at(z, R); return { x: p.x, y: p.y - up }; };
    const [z0, z1] = [Math.min(d.from, d.to), Math.max(d.from, d.to)], a = lift(z0), b = lift(z1), size = wide(d.key);
    const inside = b.x - a.x > size + 34;
    const x = inside ? (a.x + b.x) / 2 : z0 < 0 && a.x - 20 - size > 0 ? a.x - 20 : b.x + 20;
    drawn.push({ d, x, y: a.y + ((x - a.x) * UPRIGHT[1]) / UPRIGHT[0], hold: inside ? "middle" : x < a.x ? "right" : "left", lines: <>
      <line x1={a.x} x2={a.x} y1={at(z0, d.at).y} y2={a.y - 5} />
      <line x1={b.x} x2={b.x} y1={at(z1, d.at).y} y2={b.y - 5} />
      <Arrow a={a} b={b} />
    </> });
  });
  for (const d of list) if (d.along === "slope") {
    const a = at(d.from[1], d.from[0]), b = at(d.to[1], d.to[0]), mid = { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 };
    const x = Math.max(mid.x - 24, wide(d.key) / 2 + 4), y = mid.y + HIGH / 2 + 22;
    drawn.push({ d, x, y, hold: "middle", lines: <>
      <line class="slope" x1={a.x} y1={a.y} x2={b.x} y2={b.y} /><line x1={mid.x} y1={mid.y} x2={x} y2={y} />
    </> });
  }
  drawn.sort((a, b) => Number(a.d.key === hot) - Number(b.d.key === hot)); // on top

  return (
    <div class="cutaway" ref={box} data-still={!pick}>
      <canvas ref={canvas} aria-hidden="true" />
      {w > 0 && (
        <svg width={w} height={h} role="img" aria-label="The finished part, cut open, with the path of the tool">
          {[LEVEL, UPRIGHT].map((m) => (
            <g transform={flat(m)} class={m === UPRIGHT ? "face" : "face level"}>
              <path class="removed" d={stock} />
              <path class="metal" d={body} />
            </g>
          ))}
          {o.kind !== "thread" && <g transform={flat(UPRIGHT)}><PathLines plan={plan} block={0} running={false} X={same} Z={same} /></g>} {/* a thread's passes would hide its teeth */}
          <line class="centre" x1={at(left, 0).x} y1={at(left, 0).y} x2={at(end, 0).x + 22} y2={slide(at(end, 0), at(end, 0).x + 22).y} />
          {drawn.map(({ d, lines }) => (
            <g key={d.key} class="dim" data-hot={d.key === hot}><g class="under">{lines}</g><g class="over">{lines}</g></g>
          ))}
        </svg>
      )}
      {w > 0 && drawn.map(({ d, x, y, hold }) => {
        const t = label(d.key), content = <><span>{t.name}</span><strong>{t.value}</strong></>;
        const props = { key: d.key, class: "tag", "data-hot": d.key === hot, "data-hold": hold, "data-bad": bad?.has(d.key), style: { left: `${x}px`, top: `${y}px`, height: `${HIGH}px` } };
        return pick ? <button {...props} aria-label={`${t.full} ${t.value}. Change`} onClick={() => pick(d.key)}>{content}</button> : <div {...props}>{content}</div>;
      })}
    </div>
  );
}

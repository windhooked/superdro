// The last minute, one plot per quantity, with a shared time cursor.

import { useSignal } from "@preact/signals";
import { useEffect, useRef } from "preact/hooks";
import { CHART_SECONDS, samples, type Sample } from "./link";
import { unit } from "./store";
import { length } from "./units";

const H = 84, PAD = 6;

/** Round bounds with room for the data, never narrower than `least`. */
export function bounds(values: number[], least: number): [number, number] {
  let lo = Math.min(...values), hi = Math.max(...values);
  if (!values.length) [lo, hi] = [0, least];
  if (hi - lo < least) { const mid = (hi + lo) / 2; lo = mid - least / 2; hi = mid + least / 2; }
  const step = 10 ** Math.floor(Math.log10(hi - lo));
  const by = (hi - lo) / step > 5 ? step * 2 : (hi - lo) / step > 2 ? step : step / 2;
  return [Math.floor(lo / by + 1e-9) * by, Math.ceil(hi / by - 1e-9) * by];
}

function Plot({ title, of, digits, least, u, at, w }: {
  title: string; of: (s: Sample) => number; digits: number; least: number; u: string; at: Sample | null; w: number;
}) {
  const list = samples.value;
  const end = list.length ? list[list.length - 1].t : 0;
  const [lo, hi] = bounds(list.map(of), least);
  const X = (t: number) => w - PAD - ((end - t) / 1000 / CHART_SECONDS) * (w - PAD * 2);
  const Y = (v: number) => PAD + ((hi - v) / (hi - lo)) * (H - PAD * 2);
  const shown = at ?? list[list.length - 1];
  const axis = (v: number) => v.toFixed(Math.max(0, Math.min(digits, 2 - Math.floor(Math.log10(hi - lo)))));
  // A gap in the reports is a gap in the line
  const path = list.map((s, i) => `${i && s.t - list[i - 1].t < 1500 ? "L" : "M"}${X(s.t).toFixed(1)},${Y(of(s)).toFixed(1)}`).join("");
  return (
    <div class="plot">
      <p class="plot-head"><span>{title}</span><strong>{shown ? of(shown).toFixed(digits) : "\u2013"} <small>{u}</small></strong></p>
      <div class="plot-body">
        <svg width={w} height={H} role="img" aria-label={`${title}, last minute, between ${axis(lo)} and ${axis(hi)} ${u}`}>
          <line class="grid" x1={PAD} x2={w - PAD} y1={Y(hi)} y2={Y(hi)} /><line class="grid" x1={PAD} x2={w - PAD} y1={Y(lo)} y2={Y(lo)} />
          <path class="data" d={path} />
          {at && <line class="cursor" x1={X(at.t)} x2={X(at.t)} y1={0} y2={H} />}
          {shown && <circle class="dot" cx={X(shown.t)} cy={Y(of(shown))} r={4} />}
        </svg>
        <p class="scale"><span>{axis(hi)}</span><span>{axis(lo)}</span></p>
      </div>
    </div>
  );
}

export function Charts() {
  const box = useRef<HTMLDivElement>(null);
  const width = useSignal(0);
  const ago = useSignal<number | null>(null); // seconds before now, under the pointer
  useEffect(() => {
    const o = new ResizeObserver(([e]) => { width.value = Math.max(0, e.contentRect.width - 64); });
    o.observe(box.current!);
    return () => o.disconnect();
  }, []);
  const list = samples.value, w = width.value;
  const point = (e: PointerEvent) => {
    const x = e.clientX - box.current!.getBoundingClientRect().left;
    const s = ((w - PAD - x) / (w - PAD * 2)) * CHART_SECONDS;
    ago.value = s < 0 || s > CHART_SECONDS ? null : s;
  };
  const nearest = ago.value === null || !list.length ? null
    : list.reduce((best, s) => Math.abs(list[list.length - 1].t - s.t - ago.value! * 1000) < Math.abs(list[list.length - 1].t - best.t - ago.value! * 1000) ? s : best);
  const u = unit.value, more = u === "in" ? 1 : 0;
  return (
    <div class="plots" ref={box} onPointerMove={point} onPointerDown={point} onPointerLeave={() => { ago.value = null; }}>
      {w > 0 && (
        <>
          <Plot title="Spindle speed" of={(s) => s.rpm} digits={0} least={20} u="rpm" at={nearest} w={w} />
          <Plot title="Z position" of={(s) => length(s.z, u)} digits={2 + more} least={length(1, u)} u={u} at={nearest} w={w} />
          <Plot title="Z behind the spindle" of={(s) => length(s.behind, u)} digits={3 + more} least={length(0.1, u)} u={u} at={nearest} w={w} />
          <p class="when"><span>1 minute ago</span><span>{nearest ? `${((list[list.length - 1].t - nearest.t) / 1000).toFixed(1)} s ago` : "now"}</span></p>
        </>
      )}
    </div>
  );
}

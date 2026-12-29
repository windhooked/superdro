// The lathe from above, to scale: chuck on the left, operator at the bottom. X0 is on the
// centreline and Z0 at the end of the workpiece, as after touching off.

import { useSignal } from "@preact/signals";
import { useEffect, useRef } from "preact/hooks";
import { Chuck, CHUCK, chuckRadius } from "./Chuck";
import { BAR } from "./jaws";
import { last, params, phase, samples } from "./link";
import { underPower } from "./machine";
import { feed, hand, job, pitch, reading, work } from "./store";
import { lengthText } from "./units";

/** Fixed steps, so the picture does not zoom with every movement. */
export const stepScale = (s: number) => 1.25 ** Math.floor(Math.log(s) / Math.log(1.25));

/** A travel limit in the coordinates of the readout, or null while there is none. */
export function limit(pos: number, mach: number | null | undefined, value: unknown): number | null {
  return mach === null || mach === undefined || typeof value !== "number" ? null : pos + value - mach;
}

/** Where the tool goes next, as [x, z] signs; null when that is up to the operator. */
function heading(): [number, number] | null {
  const p = phase.value;
  const j = p === "thread" || p === "armed" ? "thread" : p === "feed" ? "feed" : job.value;
  if (j === "thread") return pitch.value > 0 ? [0, hand.value === "lh" ? 1 : -1] : null;
  if (j === "feed") {
    const d = feed.value.away ? 1 : -1;
    return [feed.value.axes & 2 ? d : 0, feed.value.axes & 1 ? d : 0];
  }
  return null;
}

export function Lathe() {
  const box = useRef<HTMLDivElement>(null);
  const size = useSignal({ w: 0, h: 0 });

  useEffect(() => {
    const o = new ResizeObserver(([e]) => { size.value = { w: e.contentRect.width, h: e.contentRect.height }; });
    o.observe(box.current!);
    return () => o.disconnect();
  }, []);

  const { w, h } = size.value;
  const s = last.value;
  const v = reading.value;
  const { d, len } = work.value;
  const x = s?.pos.x ?? d / 2 + 5, z = s?.pos.z ?? 5;
  const r = d / 2;

  // What has to fit, in mm
  const left = -len - CHUCK, right = Math.max(16, z + 12);
  const up = Math.max(chuckRadius(r), -x + 4) + 3, down = Math.max(chuckRadius(r) + 2, x + 12);
  const k = w && h ? stepScale(Math.min(w / (right - left), h / (up + down))) : 1;
  const ox = Math.round(Math.max(0, (w - (right - left) * k) / 2) - left * k);
  const oy = Math.round(Math.max(0, (h - (up + down) * k) / 2) + up * k);
  const X = (mm: number) => oy + mm * k; // X grows toward the operator
  const Z = (mm: number) => ox + mm * k;

  const p = params.value;
  const zMin = limit(z, s?.z_mach, p.z_travel_min_mm), zMax = limit(z, s?.z_mach, p.z_travel_max_mm);
  const xMin = limit(x, s?.x_mach, p.x_travel_min_mm), xMax = limit(x, s?.x_mach, p.x_travel_max_mm);
  const go = heading();
  const threaded = job.value === "thread" && pitch.value * k >= 3;
  const lead = pitch.value * k * (hand.value === "lh" ? -1 : 1);
  const moving = underPower(phase.value) && phase.value !== "held";
  const trail = samples.value;

  return (
    <div class="lathe" ref={box} data-offline={phase.value === "offline"}>
      {w > 0 && <Chuck left={Math.round(Z(left))} axis={oy} k={k} r={r} />}
      {w > 0 && (
        <svg width={w} height={h} role="img"
          aria-label={`Lathe seen from above. Tool at X ${lengthText(v.diameter ? x * 2 : x, v.unit)}, Z ${lengthText(z, v.unit)}`}>
          <defs>
            <linearGradient id="bar" x1="0" x2="0" y1="0" y2="1">
              {BAR.map(([at, colour]) => <stop offset={at} stop-color={colour} />)}
            </linearGradient>
            <clipPath id="on-bar"><rect x={Z(-len)} y={X(-r)} width={len * k} height={d * k} /></clipPath>
          </defs>

          <rect class="bar" x={Z(-len)} y={X(-r)} width={len * k} height={d * k} rx={0.6 * k} fill="url(#bar)" />
          {threaded && (
            <g clip-path="url(#on-bar)" class="helix">
              {Array.from({ length: Math.ceil(len / pitch.value) + 2 }, (_, i) => {
                const at = Z(0) - i * pitch.value * k;
                return <line x1={at - lead / 4} y1={X(-r)} x2={at + lead / 4} y2={X(r)} />;
              })}
            </g>
          )}
          <line class="centre" x1={0} x2={w} y1={X(0)} y2={X(0)} />

          {[zMin, zMax].map((at, i) => at !== null && Z(at) > 0 && Z(at) < w && (
            <g class="limit"><line x1={Z(at)} x2={Z(at)} y1={0} y2={h} />
              <text x={Z(at) + (i ? -6 : 6)} y={18} text-anchor={i ? "end" : "start"}>Z limit</text></g>
          ))}
          {[xMin, xMax].map((at) => at !== null && X(at) > 0 && X(at) < h && (
            <g class="limit"><line x1={0} x2={w} y1={X(at)} y2={X(at)} /><text x={w - 8} y={X(at) - 6} text-anchor="end">X limit</text></g>
          ))}

          {s && trail.length > 1 && <polyline class="trail" points={trail.map((q) => `${Z(q.z).toFixed(1)},${X(q.x).toFixed(1)}`).join(" ")} />}

          {go && s && (
            <g class="heading" data-moving={moving}>
              <line x1={Z(z)} y1={X(x)} x2={Z(z) + go[1] * 90} y2={X(x) + go[0] * 90} />
              <path d="M-12,-8 L0,0 L-12,8" transform={`translate(${Z(z) + go[1] * 96} ${X(x) + go[0] * 96}) rotate(${(Math.atan2(go[0], go[1]) * 180) / Math.PI})`} />
            </g>
          )}
          {s && (
            <g class="tool" transform={`translate(${Z(z)} ${X(x)})`} opacity={phase.value === "offline" ? 0.35 : 1}>
              <path class="shank" d={`M-15,34 L-13,18 L15,18 L19,24 L19,${h} L-15,${h} Z`} />
              <path class="insert" d={job.value === "thread" ? "M0,0 L13,22 L-13,22 Z" : "M0,0 L19,14 L5,26 L-9,12 Z"} />
              <circle class="screw" cx={job.value === "thread" ? 0 : 4} cy={14} r={3} />
            </g>
          )}
        </svg>
      )}
    </div>
  );
}

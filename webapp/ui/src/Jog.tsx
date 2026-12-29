// Hold-to-move keys. The controller stops by itself 250 ms after the last command, so a lost
// link, a hidden page or a finger that slips off always ends the movement.

import { useEffect, useRef } from "preact/hooks";
import { jogRefused, params, phase, send } from "./link";
import type { AxisName } from "./machine";
import { short } from "./units";

const REPEAT = 100, HOLD = 250; // ms

/** How far a slide goes on after the key is let go, at most. */
export const stopping = (speed: number, accel: number) => (speed * speed) / (2 * accel);

function JogKey({ axis, dir, arrow, label }: { axis: AxisName; dir: 1 | -1; arrow: string; label: string }) {
  const timer = useRef(0);
  const refused = useRef(0);
  const stop = () => {
    if (!timer.current) return;
    clearInterval(timer.current);
    timer.current = 0;
    send({ cmd: "jog_stop" });
  };
  const go = () => send({ cmd: "jog", axis, dir, ms: HOLD });
  const begin = (e: PointerEvent) => {
    if (e.button !== 0 || timer.current || phase.peek() !== "idle") return;
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    refused.current = jogRefused.peek();
    go();
    timer.current = window.setInterval(() => {
      const p = phase.peek();
      if (jogRefused.peek() !== refused.current || (p !== "jog" && p !== "idle")) stop();
      else go();
    }, REPEAT);
  };
  const inside = (e: PointerEvent) => {
    const b = (e.currentTarget as HTMLElement).getBoundingClientRect();
    if (e.clientX < b.left || e.clientX > b.right || e.clientY < b.top || e.clientY > b.bottom) stop();
  };
  useEffect(() => {
    window.addEventListener("blur", stop);
    document.addEventListener("visibilitychange", stop);
    return () => { stop(); window.removeEventListener("blur", stop); document.removeEventListener("visibilitychange", stop); };
  }, []);
  return (
    <button class="key jog" disabled={phase.value !== "idle" && phase.value !== "jog"}
      onPointerDown={begin} onPointerMove={inside} onPointerUp={stop} onPointerCancel={stop} onLostPointerCapture={stop}
      onContextMenu={(e) => e.preventDefault()}>
      <b>{arrow}</b><span>{label}</span>
    </button>
  );
}

export function JogKeys({ close }: { close: () => void }) {
  const top = Number(params.value.z_max_speed_mm_s), accel = Number(params.value.z_accel_mm_s2);
  return (
    <div class="jogs">
      <p>Hold a key to move.
        {top > 0 && accel > 0 && <><br />It speeds up to {short(top)} mm/s, then<br />needs {short(stopping(top, accel), 1)} mm to stop.</>}</p>
      <JogKey axis="z" dir={-1} arrow="←" label="To chuck" />
      <JogKey axis="z" dir={1} arrow="→" label="From chuck" />
      <JogKey axis="x" dir={-1} arrow="↑" label="To centre" />
      <JogKey axis="x" dir={1} arrow="↓" label="Outward" />
      <button class="key key-quiet" onClick={close}>Close jog</button>
    </div>
  );
}

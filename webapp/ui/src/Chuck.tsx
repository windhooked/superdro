// The chuck has a canvas of its own under the rest of the picture, so that turning it does not
// make the tablet draw everything else again.

import { useEffect, useRef } from "preact/hooks";
import { BAR, bodyColumn, jawColumn, shownRpm, smear } from "./jaws";
import { last, phase } from "./link";

const BODY = 16, JAWS = 10;
export const CHUCK = BODY + JAWS; // mm from the back of the chuck to the end of the jaws
export const chuckRadius = (r: number) => r + 11;

/** `left` and `axis` are whole pixels in the picture, `k` pixels per mm, `r` the workpiece's radius in mm. */
interface Place { left: number; axis: number; k: number; r: number }

function draw(canvas: HTMLCanvasElement, column: HTMLCanvasElement, { k, r }: Place, dpr: number, turn: number, smeared: number) {
  const g = canvas.getContext("2d")!, c = column.getContext("2d")!;
  const H = canvas.height, u = k * dpr, R = chuckRadius(r) * u;
  const pixels = c.createImageData(1, H);
  // Whole pixels, or a gap would show where two strips meet; positions in mm from the back of the chuck
  const strip = (from: number, to: number, scale = 1) => {
    const x = Math.round(from * u);
    g.drawImage(column, 0, 0, 1, H, x, (H * (1 - scale)) / 2, Math.max(1, Math.round(to * u) - x), H * scale);
  };
  const tint = (from: number, to: number, colour: string) => { g.fillStyle = colour; g.fillRect(from * u, 0, (to - from) * u, H); };
  g.clearRect(0, 0, canvas.width, H);

  // Body: rounded at both ends, with key sockets between the jaws and a mark at each jaw
  g.globalCompositeOperation = "source-over";
  bodyColumn(pixels.data, R);
  c.putImageData(pixels, 0, 0);
  const round = 1.6, steps = Math.max(2, Math.ceil(round * u));
  for (let i = 0; i < steps; i++) {
    const a = (i / steps) * round, w = round / steps + 0.5 / u;
    const scale = 1 - (0.9 * k * dpr * (1 - i / steps) ** 2) / R;
    strip(a, a + w, scale);
    strip(BODY - a - w, BODY - a, scale);
  }
  strip(round, BODY - round);
  bodyColumn(pixels.data, R, { turn: turn + 1 / 6, width: 4.5 * u, light: 0.12, smeared });
  c.putImageData(pixels, 0, 0);
  strip(6, 10.5);
  bodyColumn(pixels.data, R, { turn, width: 1.4 * u, light: 1.7, smeared });
  c.putImageData(pixels, 0, 0);
  strip(11.8, 13.6);
  g.globalCompositeOperation = "source-atop";
  tint(3.2, 3.8, "rgb(0 0 0 / 0.45)"); // where the back plate is bolted on
  tint(BODY - round, BODY, "rgb(255 255 255 / 0.1)");

  // Jaws in two steps, high at the face of the chuck
  g.globalCompositeOperation = "source-over";
  const seams = c.createImageData(1, H);
  for (const [from, to, high] of [[BODY, BODY + 4.5, 9.5], [BODY + 4.5, CHUCK, 5]]) {
    const jaws = { bar: r * u, outer: (r + high) * u, width: Math.min(8, Math.max(3, r * 1.2)) * u, edge: smeared > 0.02 ? 0 : dpr };
    jawColumn(pixels.data, seams.data, jaws, turn, smeared);
    c.putImageData(pixels, 0, 0);
    strip(from, to);
    c.putImageData(seams, 0, 0);
    strip(to - 1 / k, to);
  }
  g.globalCompositeOperation = "source-atop";
  tint(BODY, BODY + 0.7, "rgb(0 0 0 / 0.3)"); // the shadow at the face

  // A little of the workpiece past the jaws, under the start of the one in the SVG
  g.globalCompositeOperation = "destination-over";
  const shade = g.createLinearGradient(0, H / 2 - r * u, 0, H / 2 + r * u);
  for (const [at, colour] of BAR) shade.addColorStop(at, colour);
  g.fillStyle = shade;
  g.fillRect(Math.round(CHUCK * u), H / 2 - r * u, u, 2 * r * u);
}

export function Chuck(place: Place) {
  const ref = useRef<HTMLCanvasElement>(null);
  const now = useRef(place);
  now.current = place;
  useEffect(() => {
    const still = matchMedia("(prefers-reduced-motion: reduce)");
    const column = document.createElement("canvas");
    let id = 0, then = performance.now(), turn = 0.04, drawn = "";
    const frame = (t: number) => {
      id = requestAnimationFrame(frame);
      if (t - then < 12) return; // 60 a second is enough on faster screens
      const passed = Math.min(0.1, (t - then) / 1000);
      then = t;
      const canvas = ref.current;
      if (!canvas) return;
      // Without a connection nobody knows whether it turns: it stops, and is dimmed
      const rpm = phase.peek() === "offline" ? 0 : last.peek()?.rpm ?? 0;
      if (!still.matches) turn = (turn + (shownRpm(rpm) / 60) * passed) % 1;
      const smeared = still.matches && rpm ? 1 / 3 : smear(rpm);
      const p = now.current;
      const dpr = smeared > 0.05 ? 1 : Math.min(2, devicePixelRatio || 1); // smeared, nobody sees the finer pixels
      const what = [p.left, p.axis, p.k, p.r, dpr, turn, smeared].join();
      if (what === drawn) return;
      drawn = what;
      const w = Math.ceil((CHUCK + 1) * p.k * dpr), h = 2 * Math.ceil((chuckRadius(p.r) * p.k + 2) * dpr);
      if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; column.width = 1; column.height = h; }
      Object.assign(canvas.style, { left: `${p.left}px`, top: `${p.axis - h / dpr / 2}px`, width: `${w / dpr}px`, height: `${h / dpr}px` });
      draw(canvas, column, p, dpr, turn, smeared);
    };
    id = requestAnimationFrame(frame);
    return () => cancelAnimationFrame(id);
  }, []);

  return <canvas ref={ref} class="chuck" aria-hidden="true" />;
}

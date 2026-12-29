// Questions about an axis, the workpiece and the thread.

import { signal } from "@preact/signals";
import { params, phase, send } from "./link";
import { canStart, type AxisName } from "./machine";
import { askNumber } from "./Pad";
import { Choice, Sheet } from "./Sheet";
import { chooseThread, compound, cuts, depth, hand, pass, passes, pitch, reading, setup, threadName, unit, work } from "./store";
import { pitchText, samePitch, SIZES, type Grade, type Series } from "./threads";
import { IN, length, lengthText, short, toMachine } from "./units";

export const homing = signal<AxisName | null>(null);
export const threadSheet = signal(false);
export const workSheet = signal(false);

export const zero = (axis: AxisName) => send({ cmd: "zero", axis });

export function setPosition(axis: AxisName, now: string) {
  const v = reading.peek();
  askNumber({
    title: `Set ${axis.toUpperCase()}`, unit: v.unit, signed: true, now,
    hint: axis === "x" ? (v.diameter ? "Diameter at the tool" : "Radius at the tool") : "Position of the tool",
    done: (shown) => send({ cmd: "preset", axis, value: toMachine(axis, shown, v) }),
  });
}

const askLength = (title: string, mm: number, done: (mm: number) => void, max = 1000) =>
  askNumber({ title, unit: unit.peek(), now: lengthText(mm, unit.peek()), min: 0, max: length(max, unit.peek()),
    done: (n) => { if (n > 0) done(unit.peek() === "in" ? n * IN : n); } });

function HomeSheet({ axis }: { axis: AxisName }) {
  const min = params.value[`${axis}_travel_min_mm`], max = params.value[`${axis}_travel_max_mm`];
  const close = () => { homing.value = null; };
  return (
    <Sheet title={`Set the ${axis.toUpperCase()} machine zero here?`} close={close}>
      <p>The travel limits are measured from machine zero. They work from now until the controller is switched off.</p>
      {typeof min === "number" && typeof max === "number" && (
        <p>From here the slide may go <b>{short(-min)} mm</b> {axis === "z" ? "toward the chuck" : "inward"} and <b>{short(max)} mm</b> {axis === "z" ? "away from it" : "outward"}.
          {" "}You can change these limits under Settings.</p>
      )}
      <div class="row">
        <button class="key key-quiet" onClick={close}>Cancel</button>
        <button class="key key-main" onClick={() => { send({ cmd: "set_home", axis, pos: 0 }); close(); }}>Set machine zero</button>
      </div>
    </Sheet>
  );
}

function WorkSheet() {
  const w = work.value;
  return (
    <Sheet title="Workpiece in the picture" close={() => { workSheet.value = false; }}>
      <p>Only the picture uses this. It is to scale once X0 is on the centreline and Z0 at the end of the workpiece.</p>
      <div class="row">
        <button class="key chip" onClick={() => askLength("Diameter", w.d, (d) => { work.value = { ...work.peek(), d }; }, 500)}>
          <span>Diameter</span><strong>{lengthText(w.d, unit.value)} {unit.value}</strong></button>
        <button class="key chip" onClick={() => askLength("Length out of the chuck", w.len, (len) => { work.value = { ...work.peek(), len }; })}>
          <span>Length out of the chuck</span><strong>{lengthText(w.len, unit.value)} {unit.value}</strong></button>
      </div>
    </Sheet>
  );
}

export function PassTable() {
  return (
    <table class="passes">
      <thead><tr><th>Pass</th><th>Cut</th><th>Depth</th><th>Compound at {short(compound.value)}°</th></tr></thead>
      <tbody>
        {passes.value.map((p) => (
          <tr aria-current={p.n === pass.value ? "step" : undefined} data-done={p.n < pass.value} onClick={() => { pass.value = p.n; }}>
            <td>{p.n}</td><td>{p.spring ? "spring" : lengthText(p.cut, unit.value)}</td>
            <td>{lengthText(p.depth, unit.value)}</td><td>{lengthText(p.compound, unit.value)}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

function ThreadSheet() {
  const t = setup.value;
  const ok = canStart(phase.value);
  const change = (more: Partial<typeof t>) => { setup.value = { ...setup.peek(), ...more }; };
  const custom = () => askNumber({
    title: t.series === "metric" ? "Pitch" : "Threads per inch", unit: t.series === "metric" ? "mm" : "TPI",
    now: pitch.value ? short(t.series === "metric" ? pitch.value : IN / pitch.value) : undefined, min: 0,
    done: (n) => { if (n > 0) chooseThread(t.series === "metric" ? n : IN / n, {}); },
  });
  return (
    <Sheet title="Thread" wide close={() => { threadSheet.value = false; }}>
      {!ok && <p role="alert">The machine is not at rest. The thread cannot be changed now.</p>}
      <div class="thread-sheet">
        <section>
          <div class="row">
            <Choice<Series> label="Series" value={t.series} options={[["metric", "Metric"], ["imperial", "Inch"]]} pick={(series) => change({ series })} />
            <Choice<Grade> label="Grade" value={t.grade} options={[["coarse", "Coarse"], ["fine", "Fine"]]} pick={(grade) => change({ grade })} />
          </div>
          <div class="sizes">
            {SIZES[t.series][t.grade].map((s) => (
              <button class="key chip" disabled={!ok} aria-pressed={samePitch(s.pitch, pitch.value) && threadName.value === s.label}
                onClick={() => chooseThread(s.pitch, { label: s.label })}>
                <strong>{s.label}</strong><span>{pitchText(s.pitch, t.series)}</span></button>
            ))}
            <button class="key chip" disabled={!ok} aria-pressed={pitch.value > 0 && !threadName.value} onClick={custom}>
              <strong>Other</strong><span>{pitch.value > 0 && !threadName.value ? pitchText(pitch.value, t.series) : "Type a pitch"}</span></button>
          </div>
          <div class="row">
            <Choice label="Hand" value={hand.value} disabled={!ok} options={[["rh", "Right-hand"], ["lh", "Left-hand"]]} pick={(dir) => send({ cmd: "set_pitch", dir })} />
            <Choice label="Form" value={t.form} options={[["external", "External"], ["internal", "Internal"]]}
              pick={(form) => change({ form, depth: null, cuts: null })} />
          </div>
        </section>
        <section>
          {pitch.value > 0 ? (
            <>
              <div class="row">
                <button class="key chip" onClick={() => askLength("Thread depth", depth.value, (d) => change({ depth: d, cuts: null }), 20)}>
                  <span>Depth</span><strong>{lengthText(depth.value, unit.value)} {unit.value}</strong></button>
                <button class="key chip" onClick={() => askNumber({ title: "Cutting passes", whole: true, now: String(cuts.value), min: 1, max: 50, done: (n) => change({ cuts: n }) })}>
                  <span>Cuts</span><strong>{cuts.value}</strong></button>
                <button class="key chip" onClick={() => askNumber({ title: "Spring passes", whole: true, now: String(t.springs), min: 0, max: 5, done: (n) => change({ springs: n }) })}>
                  <span>Spring</span><strong>{t.springs}</strong></button>
              </div>
              <PassTable />
              <p class="quiet">Tap a row to go to that pass.</p>
            </>
          ) : <p>Choose a size to see the depth and the passes.</p>}
        </section>
      </div>
    </Sheet>
  );
}

export function Dialogs() {
  return (
    <>
      {homing.value && <HomeSheet axis={homing.value} />}
      {workSheet.value && <WorkSheet />}
      {threadSheet.value && <ThreadSheet />}
    </>
  );
}

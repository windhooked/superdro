// The run view: large numbers, a live picture, one job at a time.

import { useState } from "preact/hooks";
import { Actions, feedText, words } from "./Actions";
import { CycleSetup, CycleSheets, CyclePage, settingUp } from "./CycleView";
import { Dialogs, homing, setPosition, threadSheet, workSheet, zero } from "./dialogs";
import { JogKeys } from "./Jog";
import { Lathe } from "./Lathe";
import { last, phase, simulated } from "./link";
import { canHome, canStart, inCycle, type AxisName } from "./machine";
import { askNumber } from "./Pad";
import { Choice, Sheet } from "./Sheet";
import { activeTool, diameter, feed, hand, job, pass, passes, pitch, reading, selectTool, setup, threadName, tools, unit, view, work, type Job } from "./store";
import { pitchText } from "./threads";
import { cuttingSpeed, IN, length, lengthText, positionText, short, toDisplay } from "./units";

function Axis({ axis }: { axis: AxisName }) {
  const s = last.value, v = reading.value;
  const text = s ? positionText(toDisplay(axis, s.pos[axis], v), v.unit) : "\u2013\u2013\u2013";
  const homed = typeof s?.[`${axis}_mach`] === "number";
  const live = phase.value !== "offline";
  return (
    <section class="axis" data-live={live}>
      <h2>{axis.toUpperCase()}
        {axis === "x" && <button onClick={() => { diameter.value = !diameter.value; }} aria-label="Switch between diameter and radius">{v.diameter ? "Ø" : "R"}</button>}
      </h2>
      <button class="axis-value" disabled={!live || inCycle(phase.value)} onClick={() => setPosition(axis, text)} aria-label={`${axis.toUpperCase()} ${text} ${v.unit}. Set`}>{text}</button>
      <div class="axis-keys">
        <button class="key" disabled={!live || inCycle(phase.value)} onClick={() => zero(axis)}>Zero</button>
        <button class="key" disabled={!live || inCycle(phase.value)} onClick={() => setPosition(axis, text)}>Set</button>
        <button class="key key-quiet" data-warn={live && !homed} disabled={!canHome(phase.value)} onClick={() => { homing.value = axis; }}>{homed ? "Limits on" : "Limits off"}</button>
      </div>
    </section>
  );
}

function ToolChip() {
  const [open, setOpen] = useState(false);
  const active = tools.value.find((t) => t.number === activeTool.value);
  const free = canStart(phase.value);
  return (
    <>
      <button class="key chip" onClick={() => setOpen(true)}><span>Tool</span><strong>{active ? `T${active.number} ${active.label}` : "None"}</strong></button>
      {open && (
        <Sheet title="Tool" close={() => setOpen(false)}>
          <p>{tools.value.length ? "Selecting a tool shifts the readout by its offsets." : "There are no tools yet. Add them under Settings."}</p>
          <div class="sizes">
            {tools.value.map((t) => (
              <button class="key chip" disabled={!free} aria-pressed={t.number === activeTool.value} onClick={() => { selectTool(t.number); setOpen(false); }}>
                <strong>T{t.number}</strong><span>{t.label || "No name"}</span></button>
            ))}
          </div>
        </Sheet>
      )}
    </>
  );
}

function TurnSetup() {
  const s = last.value;
  const speed = s ? cuttingSpeed(s.pos.x, s.rpm) : 0;
  return (
    <>
      <ToolChip />
      <div class="chip fact"><span>Cutting speed at the tool</span>
        <strong>{phase.value === "offline" ? "\u2013" : unit.value === "in" ? `${Math.round(speed * 3.28084)} ft/min` : `${Math.round(speed)} m/min`}</strong></div>
    </>
  );
}

function ThreadSetup() {
  const now = passes.value.find((p) => p.n === pass.value);
  return (
    <>
      <button class="key chip" onClick={() => { threadSheet.value = true; }}><span>Thread{hand.value === "lh" ? ", left-hand" : ""}</span>
        <strong>{pitch.value > 0 ? [threadName.value, pitchText(pitch.value, setup.value.series)].filter(Boolean).join(" × ") : "Choose"}</strong></button>
      {now && (
        <>
          <button class="key chip" onClick={() => { threadSheet.value = true; }}><span>Pass</span><strong>{now.n} of {passes.value.length}{now.spring ? ", spring" : ""}</strong></button>
          <div class="chip fact"><span>Set the compound to</span><strong>{lengthText(now.compound, unit.value)} {unit.value}</strong></div>
        </>
      )}
      <ToolChip />
    </>
  );
}

function FeedSetup() {
  const f = feed.value, free = canStart(phase.value);
  const change = (more: Partial<typeof f>) => { feed.value = { ...feed.peek(), ...more }; };
  const u = unit.value;
  return (
    <>
      <button class="key chip" disabled={!free} onClick={() => askNumber({
        title: "Feed", unit: `${u}/rev`, now: short(length(f.um / 1000, u), 4), min: u === "in" ? 0.0001 : 0.001, max: u === "in" ? 0.2 : 5,
        done: (n) => change({ um: Math.max(1, Math.round((u === "in" ? n * IN : n) * 1000)) }),
      })}><span>Feed</span><strong>{feedText()}</strong></button>
      <Choice label="Slide" value={f.axes} disabled={!free} options={[[1, "Z"], [2, "X"], [3, "Both"]]} pick={(axes) => change({ axes })} />
      <Choice label="Direction" value={f.away ? 1 : 0} disabled={!free} pick={(a) => change({ away: a === 1 })}
        options={f.axes === 1 ? [[0, "To chuck"], [1, "From chuck"]] : f.axes === 2 ? [[0, "To centre"], [1, "Outward"]] : [[0, "Inward"], [1, "Outward"]]} />
      <div class="chip fact"><span>At this speed</span><strong>{short(length((f.um / 1000) * (last.value?.rpm ?? 0), u), u === "in" ? 2 : 0)} {u}/min</strong></div>
    </>
  );
}

const JOBS: [Job, string][] = [["turn", "Turn"], ["thread", "Thread"], ["feed", "Feed"], ["cycle", "Cycles"]];

export function Run() {
  const [jogging, jog] = useState(false);
  const p = phase.value, w = words();
  const free = canStart(p);
  const showJog = jogging && (free || p === "jog");
  const now = inCycle(p) ? "cycle" : job.value;
  const page = now === "cycle" && settingUp();
  return (
    <div class="run" data-phase={p} data-page={page}>
      <nav>
        <Choice<Job> label="Job" value={now} options={JOBS} disabled={!free && p !== "offline"} pick={(j) => { job.value = j; }} />
        {simulated.value && <span class="sim">Simulated machine</span>}
        <button class="key key-quiet" onClick={() => { unit.value = unit.value === "mm" ? "in" : "mm"; }} aria-label={`Units: ${unit.value}. Change`}>{unit.value}</button>
        <button class="key key-quiet" onClick={() => { view.value = "panel"; }}>Settings</button>
      </nav>
      {page ? <CyclePage /> : <>
      <div class="axes"><Axis axis="x" /><Axis axis="z" /></div>
      <div class="stage">
        <header>
          <div role="status"><h1>{w.title}</h1><p>{w.detail}</p></div>
          <button class="work" disabled={inCycle(p)} onClick={() => { workSheet.value = true; }}>Workpiece Ø {short(length(work.value.d, unit.value))} × {short(length(work.value.len, unit.value))} {unit.value}</button>
          <p class="rpm"><strong>{p === "offline" ? "\u2013" : Math.round(last.value?.rpm ?? 0)}</strong> rpm</p>
        </header>
        <Lathe />
      </div>
      </>}
      <footer>
        {showJog ? <JogKeys close={() => jog(false)} /> : (
          <div class="setup">
            {now === "cycle" ? <CycleSetup /> : now === "turn" ? <TurnSetup /> : now === "thread" ? <ThreadSetup /> : <FeedSetup />}
            {now === "cycle" && free && <ToolChip />}
            {free && <button class="key key-quiet" onClick={() => jog(true)}>Jog</button>}
          </div>
        )}
        <div class="actions"><Actions noStart={showJog} /></div>
      </footer>
      <Dialogs />
      <CycleSheets />
    </div>
  );
}

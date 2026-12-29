// The panel view, "Settings" on the screen: everything about the machine and its setup on one page.

import { Fragment, type ComponentChildren } from "preact";
import { Actions, threadText, words } from "./Actions";
import { Charts } from "./Charts";
import { Dialogs, PassTable, setPosition, threadSheet, zero } from "./dialogs";
import { last, log, onTablet, phase, port, send, simulated, status } from "./link";
import { canStart, type AxisName } from "./machine";
import { Settings } from "./Settings";
import { activeTool, passes, positions, reading, selectTool, tools, unit, view } from "./store";
import { positionText, toDisplay } from "./units";

function Card({ title, tools: extra, children, cls = "" }: { title: string; tools?: ComponentChildren; children: ComponentChildren; cls?: string }) {
  return (
    <section class={`card bg-base-200 ${cls}`}>
      <div class="card-body">
        <header class="card-top"><h2 class="card-title">{title}</h2>{extra}</header>
        {children}
      </div>
    </section>
  );
}

const at = (axis: AxisName, mm: number) => positionText(toDisplay(axis, mm, reading.value), unit.value);

function Position() {
  const s = last.value, live = phase.value !== "offline";
  const list = positions.value;
  const both = (x: number, z: number) => { send({ cmd: "preset", axis: "x", value: x }); send({ cmd: "preset", axis: "z", value: z }); };
  const save = () => {
    const now = status.peek();
    if (!now) return;
    const n = list.reduce((m, p) => Math.max(m, Number(p.label.slice(1)) || 0), 0) + 1;
    positions.value = [...list, { label: `P${n}`, ...now.pos }];
  };
  return (
    <Card title="Position" tools={<button class="btn btn-sm" disabled={!live} onClick={() => { zero("x"); zero("z"); }}>Zero both</button>}>
      <dl class="readout" data-live={live}>
        {(["x", "z"] as const).map((axis) => {
          const text = s ? at(axis, s.pos[axis]) : "\u2013\u2013\u2013";
          return (
            <div><dt>{axis.toUpperCase()}{axis === "x" && <small>{reading.value.diameter ? "Ø" : "R"}</small>}</dt>
              <dd><button disabled={!live} onClick={() => setPosition(axis, text)}>{text}</button> <small>{unit.value}</small></dd></div>
          );
        })}
      </dl>
      <header class="card-top"><h3>Saved positions</h3><button class="btn btn-sm" disabled={!live} onClick={save}>Save this one</button></header>
      {list.length ? (
        <>
          <table class="table"><tbody>
            {list.map((p, i) => (
              <tr><th>{p.label}</th><td>X {at("x", p.x)}</td><td>Z {at("z", p.z)}</td>
                <td class="ends">
                  <button class="btn btn-sm" disabled={!live || !canStart(phase.value)} onClick={() => both(p.x, p.z)}>Set readout to this</button>
                  <button class="btn btn-sm btn-ghost" aria-label={`Remove ${p.label}`} onClick={() => { positions.value = list.filter((_, j) => j !== i); }}>Remove</button>
                </td></tr>
            ))}
          </tbody></table>
          <p class="quiet">Setting the readout moves nothing. Use it to find your zero again with the tool back at that place.</p>
        </>
      ) : <p class="quiet">None saved.</p>}
    </Card>
  );
}

/** A size typed in, or nothing when it is not one. */
const size = (text: string) => (text.trim() !== "" && Number(text) >= 0 ? Number(text) : undefined);

function Tools() {
  const list = tools.value, live = phase.value !== "offline", free = canStart(phase.value);
  const change = (i: number, more: Partial<(typeof list)[number]>) => { tools.value = list.map((t, j) => (j === i ? { ...t, ...more } : t)); };
  const add = () => { tools.value = [...list, { number: list.reduce((m, t) => Math.max(m, t.number), 0) + 1, label: "", xOffset: 0, zOffset: 0 }]; };
  return (
    <Card title="Tools" tools={<button class="btn btn-sm" onClick={add}>Add tool</button>}>
      {list.length ? (
        <table class="table">
          <thead><tr><th>Tool</th><th>Name</th><th>X offset</th><th>Z offset</th><th /></tr></thead>
          <tbody>
            {list.map((t, i) => (<Fragment key={t.number}>
              <tr aria-current={t.number === activeTool.value}>
                <th>T{t.number}</th>
                <td><input class="input input-sm" aria-label={`Name of tool ${t.number}`} value={t.label} onChange={(e) => change(i, { label: e.currentTarget.value })} /></td>
                <td>{at("x", t.xOffset)}</td><td>{at("z", t.zOffset)}</td>
                <td class="ends">
                  <button class="btn btn-sm" disabled={!live} onClick={() => { const s = status.peek(); if (s) change(i, { xOffset: s.pos.x, zOffset: s.pos.z }); }}>Touch off</button>
                  <button class={`btn btn-sm ${t.number === activeTool.value ? "btn-primary" : ""}`} disabled={!free} onClick={() => selectTool(t.number)}>{t.number === activeTool.value ? "In use" : "Use"}</button>
                  <button class="btn btn-sm btn-ghost" aria-label={`Remove tool ${t.number}`} onClick={() => {
                    if (t.number === activeTool.peek()) activeTool.value = null;
                    tools.value = list.filter((_, j) => j !== i);
                  }}>Remove</button>
                </td>
              </tr>
              <tr class="edge"><td /><td colSpan={4}>
                <label>Edge <select class="select select-sm" value={t.type ?? "hss"} onChange={(e) => change(i, { type: e.currentTarget.value as "hss" | "carbide" })}>
                  <option value="hss">HSS</option><option value="carbide">Carbide</option></select></label>
                <label>Nose radius <input class="input input-sm" type="number" min="0" step="0.1" value={t.nose ?? ""} placeholder={t.type === "carbide" ? "0.4" : "0.2"}
                  onChange={(e) => change(i, { nose: size(e.currentTarget.value) })} /> mm</label>
                <label>Width for grooving <input class="input input-sm" type="number" min="0" step="0.1" value={t.width ?? ""} placeholder="3"
                  onChange={(e) => change(i, { width: size(e.currentTarget.value) || undefined })} /> mm</label>
              </td></tr>
            </Fragment>))}
          </tbody>
        </table>
      ) : <p class="quiet">No tools yet. Add one, then touch it off to store its offsets.</p>}
    </Card>
  );
}

export function Panel() {
  const w = words();
  const link = phase.value === "offline" ? "Not connected" : simulated.value ? "Simulated machine" : onTablet ? "USB" : port.value;
  return (
    <div class="panel">
      <nav data-phase={phase.value}>
        <div role="status"><h1>{w.title}</h1><p>{w.detail}</p></div>
        <span class="badge">{link}</span>
        <div class="actions"><Actions noStart /></div>
        <button class="key key-quiet" onClick={() => { view.value = "run"; }}>Run view</button>
      </nav>
      <main>
        <div>
          <Position />
          <Card title="Last minute"><Charts /></Card>
          <Card title="Events">
            {log.value.length ? (
              <ol class="log">{log.value.slice(0, 30).map((e) => <li data-bad={e.bad}><time>{e.at.toLocaleTimeString([], { hour12: false })}</time>{e.text}</li>)}</ol>
            ) : <p class="quiet">Nothing yet.</p>}
          </Card>
        </div>
        <div>
          <Card title="Thread" tools={<button class="btn btn-sm" onClick={() => { threadSheet.value = true; }}>{passes.value.length ? "Change" : "Choose"}</button>}>
            {passes.value.length ? <><p>{threadText()}</p><PassTable /></> : <p class="quiet">No pitch is set in the controller.</p>}
          </Card>
          <Tools />
        </div>
        <Card title="Machine settings" cls="across"><Settings /></Card>
      </main>
      <Dialogs />
    </div>
  );
}

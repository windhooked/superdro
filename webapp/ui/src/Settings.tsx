import { useSignal } from "@preact/signals";
import { cable, params, phase, readSettings, send, tell } from "./link";
import { askNumber } from "./Pad";
import { short } from "./units";

interface Param { key: string; label: string; unit?: string; min?: number; max?: number; whole?: boolean; signed?: boolean; fixed?: boolean }

const GROUPS: [string, Param[]][] = [
  ["Spindle", [
    { key: "spindle_ppr", label: "Encoder pulses per turn", min: 1, max: 65535, whole: true },
    { key: "spindle_quadrature", label: "Counts per pulse", min: 1, max: 4, whole: true },
    { key: "spindle_counts_per_rev", label: "Counts per turn", fixed: true },
    { key: "spindle_max_rpm", label: "Highest speed", unit: "rpm", min: 1, max: 50000, whole: true },
  ]],
  ["Z scale and travel", [
    { key: "z_scale_resolution_mm", label: "Scale resolution", unit: "mm", min: 0.0001, max: 1 },
    { key: "z_travel_min_mm", label: "Travel limit toward the chuck", unit: "mm", signed: true },
    { key: "z_travel_max_mm", label: "Travel limit away from it", unit: "mm", signed: true },
  ]],
  ["Z drive", [
    { key: "z_leadscrew_pitch_mm", label: "Leadscrew pitch", unit: "mm", min: 0.1, max: 100 },
    { key: "z_steps_per_rev", label: "Motor steps per turn", min: 1, max: 65535, whole: true },
    { key: "z_belt_ratio", label: "Belt ratio", min: 0.01, max: 100 },
    { key: "z_steps_per_mm", label: "Steps per mm", fixed: true },
    { key: "z_max_speed_mm_s", label: "Highest speed", unit: "mm/s", min: 0.1, max: 1000 },
    { key: "z_accel_mm_s2", label: "Acceleration", unit: "mm/s²", min: 1, max: 10000 },
    { key: "z_backlash_mm", label: "Backlash", unit: "mm", min: 0, max: 10 },
  ]],
  ["X scale and travel", [
    { key: "x_scale_resolution_mm", label: "Scale resolution", unit: "mm", min: 0.0001, max: 1 },
    { key: "x_is_diameter", label: "Diameter mode" },
    { key: "x_travel_min_mm", label: "Travel limit inward", unit: "mm", signed: true },
    { key: "x_travel_max_mm", label: "Travel limit outward", unit: "mm", signed: true },
  ]],
  ["X drive", [
    { key: "x_motor", label: "Cross slide has a motor" },
    { key: "x_leadscrew_pitch_mm", label: "Leadscrew pitch", unit: "mm", min: 0.1, max: 100 },
    { key: "x_steps_per_rev", label: "Motor steps per turn", min: 1, max: 65535, whole: true },
    { key: "x_belt_ratio", label: "Belt ratio", min: 0.01, max: 100 },
    { key: "x_steps_per_mm", label: "Steps per mm", fixed: true },
    { key: "x_max_speed_mm_s", label: "Highest speed", unit: "mm/s", min: 0.1, max: 1000 },
    { key: "x_accel_mm_s2", label: "Acceleration", unit: "mm/s²", min: 1, max: 10000 },
    { key: "x_backlash_mm", label: "Backlash", unit: "mm", min: 0, max: 10 },
  ]],
  ["Cycles", [
    { key: "position_tolerance_mm", label: "Scale and motor may differ by", unit: "mm", min: 0.005, max: 1 },
  ]],
  ["Threading", [
    { key: "thread_compound_angle", label: "Compound angle", unit: "°", min: 0, max: 60 },
  ]],
];

export function Settings() {
  const changed = useSignal<Record<string, number | boolean>>({});
  const have = params.value, edits = changed.value;
  const count = Object.keys(edits).length;
  const rest = phase.value === "idle" || phase.value === "fault" || phase.value === "estop";
  const set = (key: string, v: number | boolean) => { changed.value = { ...changed.peek(), [key]: v }; };
  const save = () => {
    for (const [key, v] of Object.entries(edits)) if (!send({ cmd: "config_set", key, value: String(v) })) return tell("Not saved: no link to the controller");
    send({ cmd: "config_save" });
    changed.value = {};
    readSettings();
  };
  const groups = GROUPS.map(([name, list]) => [name, list.filter((p) => p.key in have)] as const).filter(([, list]) => list.length);
  return (
    <>
      {!groups.length && <p class="quiet">{cable.value ? "Reading the settings." : "Connect the controller to see its settings."}</p>}
      <div class="settings">
        {groups.map(([name, list]) => (
          <section>
            <h3>{name}</h3>
            {list.map((p) => {
              const v = edits[p.key] ?? have[p.key];
              const dirty = p.key in edits;
              if (typeof v === "boolean") return (
                <label class="setting" data-dirty={dirty}><span>{p.label}</span>
                  <input type="checkbox" class="toggle toggle-primary" checked={v} onChange={() => set(p.key, !v)} /></label>
              );
              const text = `${short(v, 4)}${p.unit ? ` ${p.unit}` : ""}`;
              return (
                <div class="setting" data-dirty={dirty}><span>{p.label}</span>
                  {p.fixed ? <output>{text}</output> : (
                    <button class="btn btn-sm" aria-label={`${p.label}: ${text}. Change`} onClick={() => askNumber({
                      title: p.label, unit: p.unit, now: short(v, 4), min: p.min, max: p.max, whole: p.whole, signed: p.signed, done: (n) => set(p.key, n) })}>{text}</button>
                  )}
                </div>
              );
            })}
          </section>
        ))}
      </div>
      {count > 0 && (
        <div class="save">
          <p>{count === 1 ? "1 change is" : `${count} changes are`} not in the controller yet.{!rest && " Stop the machine to save."}</p>
          <button class="btn btn-ghost" onClick={() => { changed.value = {}; }}>Discard</button>
          <button class="btn btn-primary" disabled={!rest} onClick={save}>Save in the controller</button>
        </div>
      )}
    </>
  );
}

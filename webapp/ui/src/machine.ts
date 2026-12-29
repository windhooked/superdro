// What the controller reports, and what it means for the operator. No I/O here.

export type AxisName = "x" | "z";
export type Hand = "rh" | "lh";

export interface Status {
  pos: { x: number; z: number }; // mm; X is a radius
  rpm: number;
  state: string;
  pitch: number; // mm, 0 until one is set
  dir: Hand;
  els_state: string;
  els_fault?: string;
  z_backlog?: number; // steps the Z slide is behind the spindle
  x_mach?: number | null; // machine coordinates, null until homed
  z_mach?: number | null;
  estop?: boolean;
  cyc?: CycleStatus; // while a turning cycle is loaded
  cyc_done?: number; // the last one that came to its end
}

export interface CycleStatus {
  id: number;
  blk: number; // the block that runs
  n: number;
  wait: "none" | "pass" | "measure" | "part" | "dial" | "clear";
  why: "none" | "operator" | "screen" | "spindle" | "position" | "x_moved"; // it holds
  pause: boolean;
  off?: [number, number]; // scale minus motor, X and Z in um
}

export type Phase = "offline" | "estop" | "fault" | "armed" | "thread" | "feed" | "held" | "jog" | "busy" | "idle"
  | "ready" | "cycle" | "wait" | "paused" | "stopping"; // turning cycles

/**
 * The machine's phase. It follows els_state: `state` says "idle" while a thread is armed and
 * during power feed.
 */
export function phaseOf(s: Status | null): Phase {
  if (!s) return "offline";
  if (s.estop) return "estop";
  if (s.state === "alarm") return "fault";
  switch (s.els_state) {
    case "idle": return "idle";
    case "fault": return "fault";
    case "threading_armed": return "armed";
    case "threading_engaged": return "thread";
    case "threading_hold":
    case "feed_hold": return "held";
    case "feed_engaged": return "feed";
    case "jog": return "jog";
    case "cycle_ready": return "ready";
    case "cycle_run": return "cycle";
    case "cycle_wait": return "wait";
    case "cycle_hold": return "paused";
    case "cycle_stop": return "stopping";
    default: return "busy";
  }
}

export const canStart = (p: Phase) => p === "idle";
export const canHome = (p: Phase) => p === "idle" || p === "fault";
export const underPower = (p: Phase) => p === "thread" || p === "feed" || p === "held" || p === "armed";
export const inCycle = (p: Phase) => p === "ready" || p === "cycle" || p === "wait" || p === "paused" || p === "stopping";

const FAULTS: Record<string, string> = {
  backlog: "The slide could not keep up with the spindle.",
  soft_limit: "The slide reached a travel limit.",
  rate_exceeded: "That needs more speed than the slide has.",
  reversal: "The spindle reversed during a thread.",
  index_lost: "The spindle index was lost.",
  estop: "The E-stop was pressed.",
  bad_ratio: "The pitch does not work with these machine settings.",
  multistart_ppr: "The encoder cannot divide a turn into that many starts.",
  scale_mismatch: "The glass scale and the motor disagree about the movement.",
};

export const faultText = (f?: string) =>
  !f || f === "none" ? "The controller stopped the machine." : FAULTS[f] ?? f.replace(/_/g, " ");

export const say = (what: string) => what.replace(/_/g, " ");

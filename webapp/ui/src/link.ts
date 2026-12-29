// The link to the controller: a WebSocket to the Go server, or the USB port of the tablet
// through the Android app. Both carry the controller's own JSON.

import { batch, computed, signal } from "@preact/signals";
import { phaseOf, say, type Status } from "./machine";

interface Native { ready(): void; connect(): void; send(json: string): void }
declare global {
  interface Window { SuperDRONative?: Native; fromMachine?: (line: string) => void }
}

const bridge = () => (typeof window === "undefined" ? undefined : window.SuperDRONative);
export const onTablet = !!bridge();

export type Params = Record<string, number | boolean>;
export interface Sample { t: number; rpm: number; x: number; z: number; behind: number }
export interface LogEntry { at: Date; text: string; bad?: boolean }

export const status = signal<Status | null>(null); // null when there is no fresh position
export const last = signal<Status | null>(null); // the latest, however old
export const server = signal(onTablet);
export const cable = signal(false);
export const simulated = signal(false);
export const port = signal("");
export const params = signal<Params>({});
export const notice = signal<{ text: string; id: number } | null>(null);
export const samples = signal<Sample[]>([]);
export const log = signal<LogEntry[]>([]);
export const jogRefused = signal(0);

export const phase = computed(() => phaseOf(status.value));

const STALE = 1000; // ms without a position before the numbers no longer count
const SAMPLE = 200; // ms between chart points
export const CHART_SECONDS = 60;

let socket: WebSocket | null = null;
let heard = 0;
let noticeId = 0;

export function record(text: string, bad = false) {
  log.value = [{ at: new Date(), text, bad }, ...log.peek()].slice(0, 100);
}

export function tell(text: string) {
  const id = ++noticeId;
  notice.value = { text, id };
  record(text, true);
  setTimeout(() => { if (notice.peek()?.id === id) notice.value = null; }, 6000);
}

export function send(cmd: { cmd: string; [key: string]: unknown }): boolean {
  const json = JSON.stringify(cmd), native = bridge();
  if (native) { native.send(json); return true; }
  if (socket?.readyState !== WebSocket.OPEN) return false;
  socket.send(json);
  return true;
}

function onStatus(s: Status) {
  heard = Date.now();
  batch(() => {
    status.value = s;
    last.value = s;
    const list = samples.peek();
    if (!list.length || heard - list[list.length - 1].t >= SAMPLE) {
      const perMm = Number(params.peek().z_steps_per_mm) || 0;
      const from = list.findIndex((p) => heard - p.t <= CHART_SECONDS * 1000);
      samples.value = [...(from < 0 ? [] : list.slice(from)),
        { t: heard, rpm: s.rpm, x: s.pos.x, z: s.pos.z, behind: perMm ? (s.z_backlog ?? 0) / perMm : 0 }];
    }
  });
}

export interface Ack { ack: string; i?: number; ok: boolean; err?: string; params?: Params; key?: string; value?: number | boolean }

// Not in config_list, because the controller's answer would get too long
const EXTRA = ["spindle_quadrature", "spindle_counts_per_rev", "z_backlash_mm", "x_steps_per_rev", "x_leadscrew_pitch_mm",
  "x_belt_ratio", "x_steps_per_mm",
  "x_motor", "x_max_speed_mm_s", "x_accel_mm_s2", "x_backlash_mm", "position_tolerance_mm", "thread_retract_mode", "thread_retract_x_mm", "thread_compound_angle"];

// Commands whose answer someone waits for
const asked = new Map<string, (a: Ack) => void>();
const askedKey = (name: string, i?: number) => (name === "cycle_add" ? `${name}:${i}` : name);

/** Send a command and wait for the answer. Sent again when it gets lost, so only for commands that may be repeated. */
export async function ask(cmd: { cmd: string; i?: number; [key: string]: unknown }, tries = 3, ms = 1500): Promise<Ack> {
  const key = askedKey(cmd.cmd, cmd.i);
  for (let n = 0; n < tries; n++) {
    const answer = new Promise<Ack | null>((done) => {
      asked.set(key, done);
      setTimeout(() => done(null), ms);
    });
    const sent = send(cmd);
    const a = sent ? await answer : null;
    asked.delete(key);
    if (a) return a;
    if (!sent) break;
  }
  return { ack: cmd.cmd, ok: false, err: "no answer from the controller" };
}

function onAck(a: Ack) {
  const waiting = asked.get(askedKey(a.ack, a.i));
  if (waiting) return waiting(a);
  if (a.ack === "config_list" && a.ok && a.params) {
    params.value = { ...params.peek(), ...a.params };
    for (const key of EXTRA) if (!(key in a.params)) send({ cmd: "config_get", key });
  } else if (a.ack === "config_get") {
    if (a.ok && a.key !== undefined && a.value !== undefined) params.value = { ...params.peek(), [a.key]: a.value };
  } else if (!a.ok) {
    if (a.ack === "jog") jogRefused.value++;
    const name = say(a.ack);
    tell(`${name[0].toUpperCase()}${name.slice(1)} refused: ${say(a.err ?? "no reason given")}`);
  } else if (a.ack === "config_save") {
    record("Settings saved in the controller");
  }
}

export const readSettings = () => send({ cmd: "config_list" });

/** One line from the controller, or about the link to it. */
export function receive(line: string) {
  let m;
  try { m = JSON.parse(line); } catch { return; }
  if (typeof m !== "object" || m === null) return;
  if (m.pos) onStatus(m);
  else if (m.ack) onAck(m);
  else if (m.meta === "connected") {
    const fresh = m.serial && !cable.peek();
    if (!!m.serial !== cable.peek()) record(m.serial ? "Controller connected" : "Controller disconnected", !m.serial);
    batch(() => {
      cable.value = !!m.serial;
      simulated.value = !!m.sim;
      port.value = m.port || "";
      if (!m.serial) status.value = null;
    });
    if (fresh) readSettings();
  }
}

export function reconnect() {
  const native = bridge();
  if (native) native.connect();
  else socket?.close();
}

function open() {
  const ws = new WebSocket(`${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws`);
  socket = ws;
  ws.onopen = () => { server.value = true; };
  ws.onmessage = (e) => receive(e.data);
  ws.onclose = () => {
    batch(() => { server.value = false; cable.value = false; status.value = null; });
    setTimeout(open, 2000);
  };
}

export function start() {
  setInterval(() => { if (status.peek() && Date.now() - heard > STALE) status.value = null; }, 250);
  const native = bridge();
  if (native) {
    window.fromMachine = receive;
    native.ready();
  } else open();
}

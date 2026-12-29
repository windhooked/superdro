// What the machine is doing, in words, and the one or two things to do about it.

import { useEffect, useState } from "preact/hooks";
import { canCheck, checkNow, cycleWords, dialling, isLoadedHere } from "./CycleView";
import { cyc, shown, startCycle } from "./cycles";
import { cable, last, onTablet, phase, reconnect, send, server, status } from "./link";
import { canStart, faultText, inCycle, type Phase } from "./machine";
import { feed, hand, job, pass, passes, pitch, setup, threadName, unit } from "./store";
import { pitchText } from "./threads";
import { length, short } from "./units";

export const threadText = () =>
  [threadName.value, pitchText(pitch.value, setup.value.series)].filter(Boolean).join(" × ") + (hand.value === "lh" ? ", left-hand" : "");

export const feedText = () => `${short(length(feed.value.um / 1000, unit.value), 4)} ${unit.value}/rev`;

export function words(): { title: string; detail: string } {
  const s = status.value;
  if (inCycle(phase.value) || (phase.value === "idle" && job.value === "cycle")) return cycleWords();
  switch (phase.value) {
    case "offline":
      if (!server.value) return { title: "No server", detail: "The SuperDRO program on the computer is not answering." };
      if (!cable.value) return { title: "No controller", detail: "Connect the controller's USB cable." };
      return { title: "No position", detail: "The controller has stopped reporting. The numbers are old." };
    case "estop": return { title: "E-stop", detail: "Release the button, then reset the alarm. If it is released, check its wire." };
    case "fault": return { title: "Alarm", detail: faultText(s?.els_fault) };
    case "armed": return { title: "Armed", detail: "The slide starts at the next spindle index." };
    case "thread": return { title: "Threading", detail: threadText() };
    case "feed": return { title: "Feeding", detail: feedText() };
    case "held": return { title: "On hold", detail: "Resume goes on from here. Stop ends the cut." };
    case "jog": return { title: "Jogging", detail: "" };
    case "busy": return { title: "Busy", detail: "" };
  }
  if (job.value === "thread") return pitch.value > 0
    ? { title: "Ready", detail: `Pass ${pass.value} of ${passes.value.length}, ${threadText()}` }
    : { title: "Choose a thread", detail: "" };
  return { title: "Ready", detail: "" };
}

const startFeed = () => send({ cmd: "feed", um_rev: feed.peek().um, axes: feed.peek().axes, dir: feed.peek().away ? 1 : -1 });

/** False for a moment after each change, so that a double tap on Stop or Hold cannot start again. */
function useSettled(p: Phase): boolean {
  const now = `${p}:${p === "wait" ? cyc.value?.blk : ""}`;      // each question of a cycle counts
  const [seen, settle] = useState<string | null>(null);
  useEffect(() => {
    const id = setTimeout(() => settle(now), 700);
    return () => clearTimeout(id);
  }, [now]);
  return seen === now;
}

export function Actions({ noStart }: { noStart?: boolean }) {
  const p = phase.value;
  const settled = useSettled(p);
  const stop = <button class="key key-stop" onClick={() => send({ cmd: "disengage" })}>Stop</button>;
  const main = (text: string, act: () => void, ok = true) => <button class="key key-main" disabled={!ok} onClick={act}>{text}</button>;
  switch (p) {
    case "offline": return <Reconnect />;
    case "estop":
    case "fault": return main("Reset alarm", () => send({ cmd: "reset_fault" }), !status.value?.estop);
    case "armed": return main("Cancel", () => send({ cmd: "disengage" }));
    case "thread":
    case "feed": return <>{stop}{main("Feed hold", () => send({ cmd: "feed_hold" }))}</>;
    case "held": return <>{stop}{main("Resume", () => send({ cmd: "resume" }), settled)}</>;
    case "jog": return main("Stop", () => send({ cmd: "jog_stop" }));
    case "busy": return stop;
    case "ready": return <><button class="key key-quiet" onClick={() => send({ cmd: "cycle_stop" })}>Change</button>{main("Start", startCycle, settled && isLoadedHere())}</>;
    case "cycle": return <>{stop}{main("Feed hold", () => send({ cmd: "feed_hold" }))}</>;
    case "wait": return <>{stop}{main("Start", startCycle, settled && (dialling(shown.value, cyc.value, last.value?.pos.x ?? 0)?.ok ?? true))}</>;
    case "paused": return <>{stop}{main("Resume", startCycle, settled)}</>;
    case "stopping": return main("Stopping", () => {}, false);
  }
  if (noStart) return null;
  if (job.value === "thread") return main("Engage", () => send({ cmd: "engage", dir: hand.peek() }), settled && canStart(p) && pitch.value > 0);
  if (job.value === "cycle") return main("Check", checkNow, settled && canCheck());
  if (job.value === "feed") return main("Start feed", startFeed, settled && canStart(p));
  return null;
}

export function Reconnect() {
  return phase.value === "offline" && (onTablet || server.value)
    ? <button class="key key-quiet" onClick={reconnect}>Connect again</button> : null;
}

// A small drawing for each kind of operation.

import type { Kind } from "./plan";

// Workpiece, and what comes off. The chuck is on the left, the centreline at y = 16.
const ICONS: Record<Kind, [string, string]> = {
  turn: ["M2,4H18V10H46V22H18V28H2Z", "M18,4H46V10H18ZM18,22H46V28H18Z"],
  face: ["M2,4H37V28H2Z", "M37,4H46V28H37Z"],
  thread: ["M2,4H14V8H46V24H14V28H2Z", "M18,8L22,24H25L21,8ZM25,8L29,24H32L28,8ZM32,8L36,24H39L35,8ZM39,8L43,24H46L42,8Z"],
  taper: ["M2,4H12L46,11V21L12,28H2Z", "M12,4H46V11ZM12,28H46V21Z"],
  chamfer: ["M2,4H36L46,12V20L36,28H2Z", "M36,4H46V12ZM36,28H46V20Z"],
  groove: ["M2,4H22V11H31V4H46V28H31V21H22V28H2Z", "M22,4H31V11H22ZM22,21H31V28H22Z"],
  part: ["M2,4H25V28H2ZM31,4H46V28H31Z", "M25,4H31V28H25Z"],
};

export function KindIcon({ kind }: { kind: Kind }) {
  return (
    <svg class="kind-icon" viewBox="0 0 48 32" width={45} height={30} aria-hidden="true">
      <path class="stays" d={ICONS[kind][0]} />
      <path class="goes" d={ICONS[kind][1]} />
    </svg>
  );
}


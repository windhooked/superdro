// Between the controller's millimetres (X as a radius) and what the operator reads.

import type { AxisName } from "./machine";

export type Unit = "mm" | "in";
export const IN = 25.4;

export interface View { unit: Unit; diameter: boolean }

export function toDisplay(axis: AxisName, mm: number, v: View): number {
  const wide = axis === "x" && v.diameter ? mm * 2 : mm;
  return v.unit === "in" ? wide / IN : wide;
}

export function toMachine(axis: AxisName, shown: number, v: View): number {
  const mm = v.unit === "in" ? shown * IN : shown;
  return axis === "x" && v.diameter ? mm / 2 : mm;
}

/** A length that is not an axis position: a pitch, a depth, a feed. */
export const length = (mm: number, unit: Unit) => (unit === "in" ? mm / IN : mm);
export const lengthText = (mm: number, unit: Unit, digits = unit === "in" ? 4 : 3) => length(mm, unit).toFixed(digits);

const MINUS = "\u2212";

/** An axis position with its sign always in the same place. Never "minus zero". */
export function positionText(value: number, unit: Unit): string {
  const text = Math.abs(value).toFixed(unit === "in" ? 4 : 3);
  return (value < 0 && Number(text) !== 0 ? MINUS : "+") + text;
}

/** Up to `digits` decimals, without trailing zeros. */
export const short = (v: number, digits = 3) => String(Number(v.toFixed(digits))).replace("-", MINUS);

/** Cutting speed at the tool in m/min. */
export const cuttingSpeed = (radiusMm: number, rpm: number) => (2 * Math.PI * Math.abs(radiusMm) * rpm) / 1000;

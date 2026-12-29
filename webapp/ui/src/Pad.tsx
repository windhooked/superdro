// The number pad: every number is entered here, with a finger or with a keyboard.

import { signal } from "@preact/signals";
import type { ComponentChildren } from "preact";
import { useEffect } from "preact/hooks";
import { Sheet } from "./Sheet";

interface Ask {
  title: string;
  unit?: string;
  hint?: string;
  now?: string; // shown until the first digit
  signed?: boolean;
  whole?: boolean;
  min?: number;
  max?: number;
  picture?: ComponentChildren; // shows what the number is
  done: (value: number) => void;
}

const asking = signal<Ask | null>(null);
const typed = signal("");

export function askNumber(a: Ask) {
  typed.value = "";
  asking.value = a;
}

export function press(text: string, key: string, a: Pick<Ask, "signed" | "whole">): string {
  if (key === "back") return text.slice(0, -1);
  if (key === "sign") return !a.signed ? text : text.startsWith("-") ? text.slice(1) : `-${text}`;
  if (key === ".") return a.whole || text.includes(".") ? text : /\d/.test(text) ? `${text}.` : `${text}0.`;
  if (text.replace(/\D/g, "").length >= 8) return text;
  return /^-?0$/.test(text) ? text.replace("0", key) : text + key;
}

export function problem(text: string, a: Pick<Ask, "min" | "max">): string | null {
  if (!/\d/.test(text)) return "";
  const v = Number(text);
  if (a.min !== undefined && v < a.min) return `At least ${a.min}`;
  if (a.max !== undefined && v > a.max) return `At most ${a.max}`;
  return null;
}

const KEYS = ["7", "8", "9", "4", "5", "6", "1", "2", "3"];

export function NumberPad() {
  const a = asking.value;
  const wrong = a ? problem(typed.value, a) : "";
  const close = () => { asking.value = null; };
  const hit = (key: string) => { typed.value = press(typed.value, key, a!); };
  const enter = () => {
    if (!a || wrong !== null) return;
    close();
    a.done(Number(typed.value));
  };
  useEffect(() => {
    if (!a) return;
    const onKey = (e: KeyboardEvent) => {
      const key = e.key === "Backspace" ? "back" : e.key === "-" ? "sign" : e.key === "," ? "." : e.key;
      if (/^[0-9.]$|^back$|^sign$/.test(key)) hit(key);
      else if (e.key === "Enter") enter();
      else return;
      e.preventDefault();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  });
  if (!a) return null;
  const pad = (
    <>
      <output class="pad-value" data-empty={!typed.value}>
        {(typed.value || a.now || "0").replace("-", "\u2212")}{a.unit && <small>{a.unit}</small>}
      </output>
      <p class="pad-hint">{wrong || a.hint || "\u00a0"}</p>
      <div class="pad">
        {KEYS.map((k) => <button class="key" onClick={() => hit(k)}>{k}</button>)}
        <button class="key" aria-label="Change sign" disabled={!a.signed} onClick={() => hit("sign")}>±</button>
        <button class="key" onClick={() => hit("0")}>0</button>
        <button class="key" aria-label="Decimal point" disabled={a.whole} onClick={() => hit(".")}>.</button>
        <button class="key pad-back" onClick={() => hit("back")}>Delete</button>
        <button class="key key-main pad-enter" disabled={wrong !== null} onClick={enter}>Enter</button>
      </div>
    </>
  );
  return (
    <Sheet title={a.title} wide={!!a.picture} close={close}>
      {a.picture ? <div class="pad-sheet"><div>{a.picture}</div><div>{pad}</div></div> : pad}
    </Sheet>
  );
}

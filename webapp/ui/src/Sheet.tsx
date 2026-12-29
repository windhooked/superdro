import type { ComponentChildren } from "preact";
import { useEffect, useRef } from "preact/hooks";

export function Sheet({ title, close, wide, children }: { title: string; close: () => void; wide?: boolean; children: ComponentChildren }) {
  const ref = useRef<HTMLDialogElement>(null);
  useEffect(() => { ref.current?.showModal(); }, []);
  return (
    <dialog ref={ref} class={`sheet ${wide ? "sheet-wide" : ""}`} aria-label={title} onClose={close}
      onClick={(e) => { if (e.target === ref.current) close(); }}>
      <div>
        <header><h2>{title}</h2><button class="key key-quiet" onClick={close}>Close</button></header>
        {children}
      </div>
    </dialog>
  );
}

/** One of a few, side by side. */
export function Choice<T extends string | number>({ label, value, options, pick, disabled }: {
  label: string; value: T; options: [T, string][]; pick: (v: T) => void; disabled?: boolean;
}) {
  return (
    <div class="choice" role="radiogroup" aria-label={label}>
      {options.map(([v, text]) => (
        <button role="radio" aria-checked={v === value} disabled={disabled} onClick={() => pick(v)}>{text}</button>
      ))}
    </div>
  );
}

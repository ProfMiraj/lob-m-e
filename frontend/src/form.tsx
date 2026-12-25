import { useId, useLayoutEffect, useRef, type ButtonHTMLAttributes, type InputHTMLAttributes, type MouseEvent, type SelectHTMLAttributes } from 'react';

// Labelled form fields as rows of a Panel. 15 digits are always exact in a JavaScript number.
export const INTEGER = { inputMode: 'numeric', pattern: '-?[0-9]{1,15}', title: 'A whole number' } as const;

export function Field({ label, ...input }: { label: string } & InputHTMLAttributes<HTMLInputElement>) {
  const id = useId();
  return (
    <tr>
      <td><label htmlFor={id}>{label}</label></td>
      <td><input id={id} autoComplete="off" required {...input} /></td>
    </tr>
  );
}

export function Choice({ label, options, ...select }: { label: string; options: string[] } & SelectHTMLAttributes<HTMLSelectElement>) {
  const id = useId();
  return (
    <tr>
      <td><label htmlFor={id}>{label}</label></td>
      <td><select id={id} {...select}>{options.map((o) => <option key={o}>{o}</option>)}</select></td>
    </tr>
  );
}

// A button that sends or changes something. The page moves after a step, so the second click of a double click can
// land on another button. One gesture does one step: the button refuses click 2 (detail 2), and a tap in the same
// place soon after a step, because a touch screen can count both taps as 1. Keys have detail 0; App stops their repeat.
// The answer to a step can take longer than a gesture, so the button also refuses a click that comes too soon after
// it appeared, moved up or down, or stopped being busy: that click was meant for what stood there before.
// busy refuses clicks too. It is not `disabled`, which takes the keyboard focus away.
const GESTURE_MS = 500;
const GESTURE_PX = 30;
let step = { at: 0, x: 0, y: 0 };

export function Act({ busy, onClick, ...button }: { busy?: boolean } & ButtonHTMLAttributes<HTMLButtonElement>) {
  const self = useRef<HTMLButtonElement>(null);
  const changed = useRef({ at: 0, busy, top: NaN });
  useLayoutEffect(() => {
    const top = Math.round(self.current!.getBoundingClientRect().top + window.scrollY); // on the page, so a scroll is no move
    if (busy !== changed.current.busy || top !== changed.current.top) changed.current = { at: performance.now(), busy, top };
  });
  const click = (e: MouseEvent<HTMLButtonElement>) => {
    const near = Math.hypot(e.clientX - step.x, e.clientY - step.y) < GESTURE_PX && performance.now() - step.at < GESTURE_MS;
    const soon = near || performance.now() - changed.current.at < GESTURE_MS;
    if (busy || e.detail > 1 || (e.detail === 1 && soon)) return e.preventDefault(); // stops a submit too
    if (e.detail === 1) step = { at: performance.now(), x: e.clientX, y: e.clientY };
    onClick?.(e);
  };
  return <button type="button" className="act" aria-disabled={busy} {...button} ref={self} onClick={click} />;
}

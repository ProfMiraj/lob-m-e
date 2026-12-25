export const typing = (t: EventTarget | null) =>
  t instanceof HTMLElement && (t.isContentEditable || ['INPUT', 'TEXTAREA', 'SELECT'].includes(t.tagName));

const TYPING_MS = 2000; // how long the digits of a user can still be for a field that has left

// A step or a new answer can remove the control that has the focus: its row, or its form. The browser then gives the
// focus to the body, and the keyboard starts again at the top of the page. Give it to the panel around the control, or
// to the page if the panel is gone too.
export function keepFocus(main: HTMLElement) {
  let boxes: HTMLElement[] = []; // the control that has the focus, then what is around it
  let typedIn: { home: HTMLElement; until: number } | undefined; // the panel that got the focus in place of a field
  const remember = ({ target }: FocusEvent) => {
    typedIn = undefined;
    boxes = [];
    for (let e = target as HTMLElement | null; e && main.contains(e); e = e.parentElement) boxes.push(e);
  };
  const observer = new MutationObserver(() => {
    const [control] = boxes;
    if (!control || control.isConnected || document.activeElement !== document.body) return;
    const home = boxes.find((e) => e.isConnected && e.matches('.panel, main'))!;
    home.tabIndex = -1;
    home.focus({ preventScroll: true });
    if (typing(control) && home !== main) typedIn = { home, until: performance.now() + TYPING_MS };
  });
  document.addEventListener('focusin', remember);
  observer.observe(main, { childList: true, subtree: true });
  return {
    // The user can still be typing in a field that has just left: no shortcut may take that key.
    typing: (t: EventTarget | null) => typing(t) || (typedIn !== undefined && t === typedIn.home && performance.now() < typedIn.until),
    stop: () => {
      document.removeEventListener('focusin', remember);
      observer.disconnect();
    },
  };
}

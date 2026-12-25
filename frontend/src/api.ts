import { useCallback, useEffect, useRef, useState } from 'react';

// HTTP to the backend, same origin. The proxy (Caddy or Vite) sends /ops-api, /api/orders and /api/position to the ops
// service, and a fixed list of the other /api routes to the core.
// status 0: no answer. body null: an answer that is not a JSON object. Each page checks the shape it needs.
export type Answer = { status: number; body: Record<string, unknown> | null };
export type Options = { json?: unknown; token?: string; timeout?: number };

export async function request(method: string, path: string, { json, token, timeout = 10000 }: Options = {}): Promise<Answer> {
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(), timeout);
  const headers: Record<string, string> = {};
  if (json !== undefined) headers['Content-Type'] = 'application/json';
  if (token) headers.Authorization = `Bearer ${token}`;
  try {
    const res = await fetch(path, {
      method, headers, signal: abort.signal, cache: 'no-store', body: json === undefined ? undefined : JSON.stringify(json),
    });
    const body = await res.json().catch(() => null);
    return { status: res.status, body: typeof body === 'object' ? body : null };
  } catch {
    return { status: 0, body: null };
  } finally {
    clearTimeout(timer);
  }
}

// The backend said no, in the error form of the contract, and did nothing. A 503 without an error code comes from the
// proxy. That one, and any other failure, leaves the result of a command open.
export const refused = ({ status, body }: Answer) =>
  ((status >= 400 && status < 500) || status === 503) && typeof body?.error === 'string';

// Why there is no data: the backend's own words if it gave any.
export function problem(answer?: Answer): string {
  if (!answer) return 'LOADING';
  const { status, body } = answer;
  if (typeof body?.error === 'string') return `${body.error} · ${cell(body.message)}`;
  // The core and the ops service send JSON with each error, so this one comes from the proxy in front of them.
  if (status >= 500 && !body) return `NO CONNECTION TO THE SERVER, HTTP ${status}`;
  return status ? `UNREADABLE ANSWER, HTTP ${status}` : 'NO ANSWER';
}

// A value of an answer, for a table cell. React cannot draw an object, so a value of another type than the contract
// says shows as JSON.
export const cell = (v: unknown): string | number =>
  (typeof v === 'string' || typeof v === 'number' ? v : v === null || v === undefined ? '' : JSON.stringify(v));
export const isObject = (v: unknown): v is object => typeof v === 'object' && v !== null;

// GET when the page opens and on each load(). undefined: no answer yet.
export function useGet(path: string): [Answer | undefined, () => Promise<void>] {
  const [answer, setAnswer] = useState<Answer>();
  const loads = useRef(0);
  const load = useCallback(async () => {
    const n = ++loads.current;
    const next = await request('GET', path);
    if (n === loads.current) setAnswer(next); // an old answer never replaces a newer one
  }, [path]);
  useEffect(() => { load(); }, [load]);
  return [answer, load];
}

const POLL_MS = 10000;
const TIMEOUT_MS = 3000;

// GET when the page opens and POLL_MS after each answer, while the page is open. next() gives what the page then knows,
// from what it knew and the answer: undefined if the request failed or timed out, or if read() threw.
export function usePoll<T, S>(
  path: string, read: (res: Response) => Promise<T>, next: (known: S | undefined, answer?: T) => S,
): S | undefined {
  const [known, setKnown] = useState<S>();
  useEffect(() => {
    let open = true;
    let timer: ReturnType<typeof setTimeout>;
    let abort: AbortController;
    const poll = async () => {
      abort = new AbortController();
      timer = setTimeout(() => abort.abort(), TIMEOUT_MS);
      const answer = await fetch(path, { signal: abort.signal, cache: 'no-store' }).then(read).catch(() => undefined);
      if (!open) return;
      clearTimeout(timer);
      setKnown((before) => next(before, answer));
      timer = setTimeout(poll, POLL_MS);
    };
    poll();
    return () => {
      open = false;
      clearTimeout(timer);
      abort.abort();
    };
  }, [path, read, next]);
  return known;
}

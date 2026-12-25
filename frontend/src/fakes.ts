import { act, screen } from '@testing-library/react';
import { vi } from 'vitest';

// Tests only: a fake fetch that plays the contracts of docs/api.md and the ops service, and a silent socket.
// A route is 'METHOD /path'. Its reply is [status, body], a promise of one, or a function that gives one.
// A body that is a string is sent as it is. A route without a reply fails, like a server that is down.
type Reply = [status: number, body: unknown];
export type Call = { route: string; body?: string; headers: Record<string, string>; cache?: RequestCache };

export function fakeBackend(routes: Record<string, Reply | Promise<Reply> | ((call: Call) => Reply | Promise<Reply>)>) {
  const calls: Call[] = [];
  vi.stubGlobal('WebSocket', class { send() {} close() {} });
  vi.stubGlobal('fetch', async (url: string, init: RequestInit = {}) => {
    const call: Call = {
      route: `${init.method ?? 'GET'} ${url}`, body: init.body as string, headers: init.headers as Call['headers'], cache: init.cache,
    };
    calls.push(call);
    const route = routes[call.route];
    if (!route) throw new TypeError('Failed to fetch');
    const aborted = new Promise<never>((_, reject) =>
      init.signal?.addEventListener('abort', () => reject(new Error('aborted'))));
    const [status, body] = await Promise.race([typeof route === 'function' ? route(call) : route, aborted]);
    return { status, json: async () => JSON.parse(typeof body === 'string' ? body : JSON.stringify(body)) };
  });
  const sent = (method: string) => calls.filter((c) => c.route.startsWith(method));
  return { routes, calls, sent };
}

export const NEVER = new Promise<Reply>(() => {});
export const wait = (ms = 0) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });
export const panel = (name: string | RegExp) => screen.getByRole('region', { name });
export const rows = (name: string | RegExp) =>
  [...panel(name).querySelectorAll('tbody tr')].map((r) => [...r.children].map((c) => c.textContent));

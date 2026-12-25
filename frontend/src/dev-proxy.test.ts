// @vitest-environment node
import { afterEach, expect, it, vi } from 'vitest';
import type { ProxyOptions } from 'vite';
import config from '../vite.config';

// `npm run dev` stands in for Caddy, so the pages reach a core and an ops service on this machine without Docker.
const server = config.server!;
afterEach(() => vi.unstubAllEnvs());

/** Where a request goes, or undefined for the page itself. As in Vite, the first key that matches decides. */
function way(url: string, proxy = server.proxy) {
  const [, rule] = Object.entries(proxy as Record<string, ProxyOptions>)
    .find(([key]) => (key.startsWith('^') ? new RegExp(key).test(url) : url.startsWith(key))) ?? [];
  return rule && `${rule.target}${rule.rewrite ? rule.rewrite(url) : url}`;
}

it.each(['/api/orders', '/api/orders/4?symbol=DEMO', '/api/position'])('sends %s to the ops service as it is', (url) => {
  expect(way(url)).toBe(`http://127.0.0.1:8000${url}`);
});

it.each(['/health', '/book/DEMO', '/book/DEMO?depth=5', '/trades?limit=5', '/metrics', '/benchmarks', '/replay'])(
  'sends /api%s to the core without /api', (path) => {
    expect(way(`/api${path}`)).toBe(`http://127.0.0.1:8080${path}`);
  });

// The order routes of the core have no login, so no spelling may reach them. /events shows the orders of all accounts.
it.each(['/api//orders', '/apiorders', '/api/\\orders', '/api//position', '/api/events', '/api', '/api/', '/api/healthy',
  '/api/book/', '/api/book/../orders', '/api/book/..\\orders', '/api/%6Frders', '/API/orders'])(
  'sends %s nowhere', (url) => {
    expect(way(`${url}?account=7`)).toBeUndefined();
  });

it('sends /ws/ to the core and /ops-api to the ops service, both as they are', () => {
  expect(way('/ws/')).toBe('ws://127.0.0.1:8080/ws/');
  expect(way('/ops-api/me')).toBe('http://127.0.0.1:8000/ops-api/me');
});

it('takes the addresses that LOB_LISTEN and LOB_OPS_LISTEN give', async () => {
  vi.stubEnv('LOB_LISTEN', '127.0.0.1:18080');
  vi.stubEnv('LOB_OPS_LISTEN', '127.0.0.1:18000');
  vi.resetModules();
  const { proxy } = (await import('../vite.config')).default.server!;
  expect(['/api/health', '/ws/', '/api/orders', '/api/position', '/ops-api/me'].map((url) => way(url, proxy))).toEqual([
    'http://127.0.0.1:18080/health', 'ws://127.0.0.1:18080/ws/', 'http://127.0.0.1:18000/api/orders',
    'http://127.0.0.1:18000/api/position', 'http://127.0.0.1:18000/ops-api/me']);
});

it('listens on localhost only', () => {
  expect(server.host).toBeUndefined(); // the default of Vite
});

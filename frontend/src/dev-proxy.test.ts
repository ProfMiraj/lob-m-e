// @vitest-environment node
import { afterEach, expect, it, vi } from 'vitest';
import type { ProxyOptions } from 'vite';
import config from '../vite.config';

// `npm run dev` stands in for Caddy, so the pages reach a core and an ops service on this machine without Docker.
const server = config.server!;
afterEach(() => vi.unstubAllEnvs());
const proxy = server.proxy as Record<string, ProxyOptions>;

it('sends /api to the core without the prefix, and /ws to the core with it', () => {
  expect(proxy['/api'].target).toBe('http://127.0.0.1:8080');
  expect(proxy['/api'].rewrite!('/api/orders?account=7')).toBe('/orders?account=7');
  expect(proxy['/ws']).toEqual({ target: 'ws://127.0.0.1:8080', ws: true });
});

it('sends /ops-api to the ops service with the prefix', () => {
  expect(proxy['/ops-api']).toEqual({ target: 'http://127.0.0.1:8000' });
});

it('takes the addresses that LOB_LISTEN and LOB_OPS_LISTEN give', async () => {
  vi.stubEnv('LOB_LISTEN', '127.0.0.1:18080');
  vi.stubEnv('LOB_OPS_LISTEN', '127.0.0.1:18000');
  vi.resetModules();
  const moved = (await import('../vite.config')).default.server!.proxy as Record<string, ProxyOptions>;
  expect([moved['/api'].target, moved['/ws'].target, moved['/ops-api'].target])
    .toEqual(['http://127.0.0.1:18080', 'ws://127.0.0.1:18080', 'http://127.0.0.1:18000']);
});

it('listens on localhost only', () => {
  expect(server.host).toBeUndefined(); // the default of Vite
});

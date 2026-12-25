// @vitest-environment node
import { expect, it } from 'vitest';
import type { ProxyOptions } from 'vite';
import config from '../vite.config';

// `npm run dev` stands in for Caddy, so the pages reach a core and an ops service on this machine without Docker.
const server = config.server!;
const proxy = server.proxy as Record<string, ProxyOptions>;

it('sends /api to the core without the prefix, and /ws to the core with it', () => {
  expect(proxy['/api'].target).toBe('http://127.0.0.1:8080');
  expect(proxy['/api'].rewrite!('/api/orders?account=7')).toBe('/orders?account=7');
  expect(proxy['/ws']).toEqual({ target: 'ws://127.0.0.1:8080', ws: true });
});

it('sends /ops-api to the ops service with the prefix', () => {
  expect(proxy['/ops-api']).toEqual({ target: 'http://127.0.0.1:8000' });
});

it('listens on localhost only', () => {
  expect(server.host).toBeUndefined(); // the default of Vite
});

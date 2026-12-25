import { defineConfig } from 'vitest/config';
import react from '@vitejs/plugin-react';
declare const process: { env: Record<string, string | undefined> }; // the types of Node are not installed
const core = process.env.LOB_LISTEN || '127.0.0.1:8080';
const ops = process.env.LOB_OPS_LISTEN || '127.0.0.1:8000';
export default defineConfig({
  plugins: [react()],
  server: {
    // /design imports ../design-doc/*.md (T24); the dev server may read that folder and nothing else outside.
    fs: { allow: ['.', '../design-doc'] },
    // The routes that docs/api.md and docs/ops-api.md give, to a core and an ops service on this machine: the demo
    // then needs no Docker. The core has no /api in its paths, so /api goes away here. `vite preview` (run.py) uses
    // the same rules.
    proxy: {
      '/api': { target: `http://${core}`, rewrite: (path) => path.replace(/^\/api/, '') },
      '/ws': { target: `ws://${core}`, ws: true },
      '/ops-api': { target: `http://${ops}` },
    },
  },
  test: { environment: 'jsdom', css: true },
});

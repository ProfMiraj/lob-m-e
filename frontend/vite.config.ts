import { defineConfig } from 'vitest/config';
import react from '@vitejs/plugin-react';
export default defineConfig({
  plugins: [react()],
  server: {
    // /design imports ../design-doc/*.md (T24); the dev server may read that folder and nothing else outside.
    fs: { allow: ['.', '../design-doc'] },
    // The routes of deploy/Caddyfile, to a core and an ops service on this machine: the demo then needs no Docker.
    proxy: {
      '/api': { target: 'http://127.0.0.1:8080', rewrite: (path) => path.replace(/^\/api/, '') },
      '/ws': { target: 'ws://127.0.0.1:8080', ws: true },
      '/ops-api': { target: 'http://127.0.0.1:8000' },
    },
  },
  test: { environment: 'jsdom', css: true },
});

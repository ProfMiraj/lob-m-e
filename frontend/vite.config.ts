import { defineConfig } from 'vitest/config';
import react from '@vitejs/plugin-react';
export default defineConfig({
  plugins: [react()],
  // /design imports ../design-doc/*.md (T24); the dev server may read that folder and nothing else outside.
  server: { fs: { allow: ['.', '../design-doc'] } },
  test: { environment: 'jsdom', css: true },
});

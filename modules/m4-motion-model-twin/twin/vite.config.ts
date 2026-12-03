// Build and test settings of the twin.
//
//   npm run dev            stand-alone page with live reload
//   npm run build          type-check and production build into dist/
//   npm run test:unit      unit tests (Vitest, no browser needed)
//   npm run test:browser   browser tests (Playwright, starts the dev server itself)

import { defineConfig } from 'vitest/config';

export default defineConfig({
  // Relative paths, so the built page also works from a sub-folder of another web app.
  base: './',
  server: {
    host: '127.0.0.1',
    port: 5174,
    strictPort: true,
  },
  preview: {
    host: '127.0.0.1',
    port: 5174,
    strictPort: true,
  },
  build: {
    target: 'es2022',
    chunkSizeWarningLimit: 900,
  },
  test: {
    environment: 'node',
    include: ['tests/unit/**/*.test.ts'],
    globalSetup: ['tests/support/unit-setup.ts'],
  },
});

// Browser tests of the twin (Playwright). They start the twin's own dev server.
//
//   npm run test:browser
//
// Playwright's own Chromium is used by default (installed with
// `npx playwright install chromium`). Set M4_BROWSER_PATH to the path of another
// Chrome or Chromium to use that one instead.

import { defineConfig } from '@playwright/test';

const PORT = 5174;
const browserPath = process.env.M4_BROWSER_PATH;

export default defineConfig({
  testDir: 'tests/browser',
  globalSetup: './tests/support/browser-setup.ts',
  outputDir: 'test-results',
  fullyParallel: false,
  workers: 1,
  retries: 0,
  timeout: 420_000,
  reporter: [['list']],
  use: {
    baseURL: `http://127.0.0.1:${PORT}`,
    viewport: { width: 1280, height: 720 },
    launchOptions: {
      ...(browserPath ? { executablePath: browserPath } : {}),
      // A computer without a graphics card (a CI runner) draws WebGL in software.
      args: ['--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
    },
  },
  webServer: {
    command: `npx vite --port ${PORT} --strictPort`,
    url: `http://127.0.0.1:${PORT}`,
    reuseExistingServer: true,
    timeout: 120_000,
  },
});

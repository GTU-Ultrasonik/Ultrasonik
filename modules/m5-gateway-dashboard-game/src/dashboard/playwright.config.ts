import { defineConfig } from "@playwright/test";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));

// Automated browser tests of the dashboard (R5.5, R5.7, R5.8, R5.9a).
// Each server is the real gateway with mock modules (standins/dev_stack.py) serving dist/.
// Run `npm run build` first. PYTHON selects the interpreter (default: python on Windows, python3 elsewhere).
const py = process.env.PYTHON ?? (process.platform === "win32" ? "python" : "python3");
const stack = path.resolve(here, "../../standins/dev_stack.py");
const fixture = path.resolve(here, "../../fixtures/session_demo.jsonl");
const dist = path.resolve(here, "dist");
const logs = path.resolve(here, "test-results/logs");

const server = (port: number, extra: string) => ({
  command: `"${py}" "${stack}" --http-port ${port} --web-dir "${dist}" --log-dir "${logs}" ${extra}`,
  url: `http://127.0.0.1:${port}/api/status`,
  reuseExistingServer: false,
  timeout: 30_000,
  stdout: "ignore" as const,
});

export default defineConfig({
  testDir: "tests",
  timeout: 120_000,
  workers: 1,
  fullyParallel: false,
  reporter: [["list"], ["json", { outputFile: "test-results/results.json" }]],
  use: { headless: true, viewport: { width: 1280, height: 900 }, acceptDownloads: true, trace: "off" },
  webServer: [
    server(8095, ""),                                     // live with mock modules
    server(8096, `--replay "${fixture}" --loop`),         // replay of a recorded session
    server(8097, "--silent m4"),                          // M4 ignores commands
  ],
});

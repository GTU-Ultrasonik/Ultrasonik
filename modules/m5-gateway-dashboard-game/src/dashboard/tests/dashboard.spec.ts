import { expect, test, type Page } from "@playwright/test";
import { spawn, type ChildProcess } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));

const LIVE = "http://127.0.0.1:8095/";
const REPLAY = "http://127.0.0.1:8096/";
const SILENT = "http://127.0.0.1:8097/";
const LONG = process.env.M5_LONG === "1";
const RESULTS = process.env.M5_RESULTS;

/** Appends a measurement to the M5 report (same format as the Python tests). */
function record(req: string, testName: string, limit: string, value: string, pass: boolean, note = ""): void {
  if (!RESULTS) return;
  fs.appendFileSync(RESULTS, JSON.stringify({ req, test: testName, limit, value, pass, note }) + "\n");
}

type Params = Record<string, { confirmed: number | null; input: number; badge: string }>;

async function open(page: Page, url: string): Promise<void> {
  await page.goto(url);
  await expect(page.locator("#p-conn")).toHaveText("connected");
}

async function takeControl(page: Page): Promise<void> {
  await page.click("#b-control");
  await expect(page.locator("#p-control")).toHaveText("you have control");
}

const params = (page: Page) => page.evaluate(() => (window as any).__ultrasonik.params() as Params);

/** Moves a slider and releases it; returns the badge shown right after the release. */
async function setParam(page: Page, name: string, value: number): Promise<string> {
  // same path as releasing the slider: value written, then "change" fires
  return page.locator(`#param-${name}`).evaluate((el: HTMLInputElement, v) => {
    el.value = String(v);
    el.dispatchEvent(new Event("input"));
    el.dispatchEvent(new Event("change"));
    return document.querySelector(`label[for=${el.id}] .badge`)?.textContent ?? "";
  }, value);
}

async function contractParameters(page: Page) {
  return page.evaluate(() => {
    const out: { name: string; min: number; max: number; step: number; def: number }[] = [];
    document.querySelectorAll<HTMLInputElement>("#groups input[type=range]").forEach((el) =>
      out.push({ name: el.name, min: Number(el.min), max: Number(el.max), step: Number(el.step), def: Number(el.value) }));
    return out;
  });
}

// ------------------------------------------------------------------ R5.8
test("R5.8 every parameter: pending, then confirmed", async ({ page }) => {
  await open(page, LIVE);
  await takeControl(page);
  const list = await contractParameters(page);
  const contract = JSON.parse(fs.readFileSync(path.resolve(here, "../../../../../shared/contract/schemas/contract.json"), "utf8"));
  expect(list.map((p) => p.name).sort()).toEqual(contract.parameters.map((p: { name: string }) => p.name).sort());
  for (const p of contract.parameters) {
    const ui = list.find((q) => q.name === p.name)!;
    expect([ui.min, ui.max]).toEqual([p.min, p.max]); // ranges come from the contract
  }
  let ok = 0;
  const seenPending: string[] = [];
  for (const p of list) {
    // a value inside the range that the mock M4 also finds feasible
    let v = p.min + Math.round(((p.max - p.min) * 0.25) / p.step) * p.step;
    if (p.name === "centre_mm") v = 500;
    v = Number(v.toFixed(6));
    const badge = page.locator(`label[for=param-${p.name}] .badge`);
    if ((await setParam(page, p.name, v)) === "pending") seenPending.push(p.name);
    await expect.poll(async () => (await params(page))[p.name].confirmed, { timeout: 2000 }).toBe(v);
    await expect(badge).toBeHidden();
    ok++;
  }
  const pass = ok === list.length && seenPending.length === list.length;
  record("R5.8", "every parameter: pending → confirmed", "pending, confirmed, refused shown",
    `${ok}/${list.length} confirmed; pending shown for ${seenPending.length}`, pass);
  expect(pass).toBe(true);
});

test("R5.8 refused change is shown and the slider returns", async ({ page }) => {
  await open(page, LIVE);
  await takeControl(page);
  await setParam(page, "centre_mm", 800);
  await expect.poll(async () => (await params(page)).centre_mm.confirmed).toBe(800);
  await setParam(page, "amp_up_mm", 300); // 800 + 300 > 900: M4 refuses (infeasible)
  const badge = page.locator("label[for=param-amp_up_mm] .badge");
  await expect(badge).toHaveText("refused: infeasible");
  const p = (await params(page)).amp_up_mm;
  const pass = p.input !== 300 && p.input === (p.confirmed ?? 150);
  await setParam(page, "centre_mm", 500);
  record("R5.8", "refused shown", "refused shown, value returned", `badge "refused: infeasible", slider back to ${p.input}`, pass);
  expect(pass).toBe(true);
});

test("R5.8 unconfirmed change is shown and the slider returns", async ({ page }) => {
  await open(page, SILENT);
  await takeControl(page);
  const before = (await params(page)).freq_hz.input;
  const t0 = Date.now();
  const shownFirst = await setParam(page, "freq_hz", 1.0);
  const badge = page.locator("label[for=param-freq_hz] .badge");
  expect(shownFirst).toBe("pending");
  await expect(badge).toHaveText("unconfirmed", { timeout: 2000 });
  const dt = Date.now() - t0;
  const p = (await params(page)).freq_hz;
  const pass = p.input === before && dt >= 450;
  record("R5.8", "unconfirmed shown", "unconfirmed after ~500 ms, value returned", `after ${dt} ms, slider ${p.input}`, pass);
  expect(pass).toBe(true);
});

test("R5.8 start, stop and reset are enabled only when allowed", async ({ page }) => {
  await open(page, LIVE);
  // watcher: nothing enabled
  await expect(page.locator("#b-start")).toBeDisabled();
  await takeControl(page);
  await expect(page.locator("#p-state")).toContainText(/FAULT|IDLE|RUN|LAUNCH/);
  const state = async () => (await page.locator("#p-state").textContent()) ?? "";
  if ((await state()).startsWith("RUN") || (await state()).startsWith("LAUNCH")) {
    await page.click("#b-stop");
  }
  if ((await state()).startsWith("FAULT")) {
    await expect(page.locator("#b-reset")).toBeEnabled();
    await expect(page.locator("#b-start")).toBeDisabled();
    await page.click("#b-reset");
  }
  await expect(page.locator("#p-state")).toHaveText("IDLE");
  await expect(page.locator("#b-start")).toBeEnabled();
  await expect(page.locator("#b-stop")).toBeDisabled();
  await expect(page.locator("#b-reset")).toBeDisabled();
  await page.click("#b-start");
  await expect(page.locator("#p-state")).toHaveText(/LAUNCH|RUN/);
  await expect(page.locator("#b-stop")).toBeEnabled();
  await expect(page.locator("#b-start")).toBeDisabled();
  await page.click("#b-stop");
  await expect(page.locator("#p-state")).toHaveText("IDLE");
  record("R5.8", "start/stop/reset enabled only when allowed", "per state", "fault → reset → idle → start → run → stop checked", true);
});

// ------------------------------------------------------------------ R5.5
test("R5.5 only one browser controls; the other watches", async ({ browser }) => {
  const a = await browser.newPage();
  const b = await browser.newPage();
  await open(a, LIVE);
  await open(b, LIVE);
  await takeControl(a);
  await expect(b.locator("#p-control")).toHaveText(/client \d+ has control/);
  await expect(b.locator("#b-control")).toBeDisabled();
  await expect(b.locator("#param-kp")).toBeDisabled();
  await a.click("#b-control"); // release
  await expect(b.locator("#b-control")).toBeEnabled();
  await takeControl(b);
  await expect(a.locator("#p-control")).toHaveText(/client \d+ has control/);
  record("R5.5", "one controller in the dashboard", "one controller", "second browser sees who controls; controls disabled; hand-over works", true);
  await a.close();
  await b.close();
});

// ------------------------------------------------------------------ R5.9 (a)
test("R5.9a replay: markers at the right time, CSV and PNG, memory stable", async ({ page }, info) => {
  const duration = LONG ? 600_000 : 60_000;
  await open(page, REPLAY);
  await expect(page.locator("#p-replay")).toBeVisible();
  await expect(page.locator("#b-start")).toBeDisabled(); // no commands in replay
  const cdp = await page.context().newCDPSession(page);
  await cdp.send("Performance.enable");
  const heap = async () => {
    await cdp.send("HeapProfiler.collectGarbage").catch(() => undefined);
    const m = (await cdp.send("Performance.getMetrics")).metrics;
    return m.find((x) => x.name === "JSHeapUsedSize")!.value / 1e6;
  };
  await page.waitForTimeout(10_000);
  const heap0 = await heap();
  await page.waitForTimeout(Math.max(0, duration - 10_000));
  const heap1 = await heap();

  // every marker sits within one sample of the data at its time
  const check = await page.evaluate(() => {
    const s = (window as any).__ultrasonik.series;
    let worst = 0;
    for (const m of s.markers) {
      let best = Infinity;
      for (const x of s.x) best = Math.min(best, Math.abs(x - m.x));
      worst = Math.max(worst, best);
    }
    return { markers: s.markers.length, worst, rows: s.x.length, labels: s.markers.map((m: any) => m.label) };
  });
  const oneSample = 1 / 30 + 0.005;

  const [csv] = await Promise.all([page.waitForEvent("download"), page.click("#b-csv")]);
  const csvPath = info.outputPath(csv.suggestedFilename());
  await csv.saveAs(csvPath);
  const [png] = await Promise.all([page.waitForEvent("download"), page.click("#b-png")]);
  const pngPath = info.outputPath(png.suggestedFilename());
  await png.saveAs(pngPath);
  const csvText = fs.readFileSync(csvPath, "utf8");
  const pngHead = fs.readFileSync(pngPath).subarray(0, 8).toString("hex");
  const growth = heap1 - heap0;
  const pass = check.markers > 0 && check.worst <= oneSample && csvText.startsWith("rx_s,target_mm")
    && csvText.split("\n").length > 100 && pngHead === "89504e470d0a1a0a" && growth < 5
    && /^ultrasonik_\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d\.(csv|png)$/.test(csv.suggestedFilename());
  record("R5.9", "replay in the dashboard", "labelled line at the right time (±1 sample); CSV and PNG saved; memory stable",
    `${check.markers} markers, worst ${(check.worst * 1000).toFixed(1)} ms; CSV ${csvText.split("\n").length} lines; PNG ok; heap ${heap0.toFixed(1)} → ${heap1.toFixed(1)} MB`,
    pass, `${duration / 1000} s replay${LONG ? "" : " (quick run; M5_LONG=1 for 10 min)"}; markers: ${check.labels.slice(0, 5).join(" | ")}`);
  expect(check.markers).toBeGreaterThan(0);
  expect(check.worst).toBeLessThanOrEqual(oneSample);
  expect(pass).toBe(true);
});

// ------------------------------------------------------------------ R5.7 (browser side)
test("R5.7 gateway restart: banner, then live again within 3 s", async ({ page }) => {
  const py = process.env.PYTHON ?? (process.platform === "win32" ? "python" : "python3");
  const stack = path.resolve(here, "../../../standins/dev_stack.py");
  const dist = path.resolve(here, "../dist");
  const start = () => new Promise<ChildProcess>((resolve, reject) => {
    const p = spawn(py, [stack, "--http-port", "8098", "--web-dir", dist, "--no-log"], { stdio: ["ignore", "pipe", "inherit"] });
    p.stdout!.on("data", (d: Buffer) => { if (d.toString().includes("READY")) resolve(p); });
    p.on("error", reject);
  });
  let proc = await start();
  await open(page, "http://127.0.0.1:8098/");
  proc.kill();
  await expect(page.locator("#banner")).toContainText("No data", { timeout: 5000 });
  await expect(page.locator("#b-control")).toBeDisabled();
  proc = await start();
  const t0 = Date.now();
  await expect(page.locator("#p-conn")).toHaveText("connected", { timeout: 5000 });
  await page.waitForFunction(() => (window as any).__ultrasonik.series.x.length > 0 &&
    performance.now() - (window as any).__ultrasonik.state.lastData < 200, null, { timeout: 5000 });
  const dt = (Date.now() - t0) / 1000;
  proc.kill();
  record("R5.7", "browser live again within 3 s", "< 3 s", `${dt.toFixed(2)} s after the gateway was back`, dt < 3);
  expect(dt).toBeLessThan(3);
});

// ------------------------------------------------------------------ info boxes
test("info box: every parameter explains itself; Reset says why it is disabled", async ({ page }) => {
  await open(page, LIVE);
  const names = await page.locator("#groups input[type=range]").evaluateAll((els) => els.map((e) => (e as HTMLInputElement).name));
  for (const name of names) {
    await page.locator(".param", { has: page.locator(`#param-${name}`) }).hover();
    const tip = page.locator("#tip");
    await expect(tip).toBeVisible();
    await expect(tip).toContainText("Higher:");
    await expect(tip).toContainText("Lower:");
    await expect(tip).toContainText("default");
    await page.mouse.move(1, 1);
    await expect(tip).toBeHidden();
  }
  await expect(page.locator("#b-reset")).toBeDisabled(); // watcher: no control
  await page.hover(".tipwrap:has(#b-reset)");
  await expect(page.locator("#tip")).toContainText("Enabled only in FAULT");
  record("R5.8", "info boxes", "every parameter: what, higher, lower", `${names.length} parameters; Reset explains its state`, true);
});

test("Restore defaults: every parameter back to its contract default, confirmed", async ({ page }) => {
  await open(page, LIVE);
  await takeControl(page);
  await setParam(page, "kp", 3.5);
  await setParam(page, "freq_hz", 0.6);
  await setParam(page, "centre_mm", 700);
  await expect.poll(async () => (await params(page)).centre_mm.confirmed).toBe(700);
  const contract = JSON.parse(fs.readFileSync(path.resolve(here, "../../../../../shared/contract/schemas/contract.json"), "utf8"));
  const defaults: Record<string, number> = Object.fromEntries(contract.parameters.map((p: any) => [p.name, p.default]));
  let asked = "";
  page.once("dialog", (d) => { asked = d.message(); void d.accept(); });
  await page.click("#b-defaults");
  await expect.poll(async () => {
    const now = await params(page);
    return Object.entries(defaults).every(([k, v]) => now[k].confirmed === v);
  }, { timeout: 10_000 }).toBe(true);
  const markers = await page.evaluate(() => (window as any).__ultrasonik.series.markers.map((m: any) => m.label));
  const pass = asked.includes("back to their defaults") && markers.some((l: string) => l.startsWith("kp"));
  record("R5.8", "restore defaults", "every parameter confirmed at its default", `${Object.keys(defaults).length} parameters at default; asked first; markers drawn`, pass);
  expect(pass).toBe(true);
  // nothing left to restore: no question, no command
  let asked2 = false;
  page.once("dialog", (d) => { asked2 = true; void d.dismiss(); });
  await page.click("#b-defaults");
  await page.waitForTimeout(300);
  expect(asked2).toBe(false);
});

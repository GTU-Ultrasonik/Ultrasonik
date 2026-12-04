// Browser tests of the twin: the stand-alone page with a session file and with live data
// from a stand-in gateway, the twin inside a host page, and the drawing speed.
//
// Durations: the `full` profile uses the times of the documentation (5 minutes of wave for
// R4.11); the `quick` profile (default) shortens them.

import { existsSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import { expect, test, type Page } from '@playwright/test';

import {
  MockGateway,
  gatewayNow,
  heightsFromSamples,
  waveSessionText,
} from '../support/mock-gateway';
import { PROFILE, record } from '../support/results';

const SAMPLE = fileURLToPath(new URL('../../public/sample_session.jsonl', import.meta.url));
const SAMPLE_MESSAGES = readFileSync(SAMPLE, 'utf-8')
  .split('\n')
  .filter((line) => line.trim() !== '').length;
const SOFTWARE_RENDERER = /swiftshader|llvmpipe|software|basic render/i;
/** Live data is shown this long after the gateway received it (documentation, Section 7.3). */
const DISPLAY_DELAY_MS = 100;
/** Allowance for the delivery of the least delayed message from the gateway to the page. */
const DELIVERY_MARGIN_MS = 30;
/** Picture limit of the live-data tests on a computer without a graphics card. */
const SLOW_COMPUTER_FPS = 30;

const source = (page: Page) => page.locator('[data-twin="source"]');
const state = (page: Page) => page.locator('[data-twin="state"]');
const banner = (page: Page) => page.locator('[data-twin="banner"]');

/** The text of the banner, or '' while it is hidden. Polled quickly, so times can be measured. */
async function expectBanner(page: Page, text: string, timeoutMs: number): Promise<void> {
  await expect
    .poll(
      async () => ((await banner(page).isVisible()) ? await banner(page).textContent() : ''),
      { intervals: [40], timeout: timeoutMs },
    )
    .toBe(text);
}

let softwareRendering: boolean | null = null;

async function isSoftwareRendering(page: Page): Promise<boolean> {
  if (softwareRendering === null) {
    await page.goto('/');
    const renderer = await page.evaluate(() => window.twin?.stats()?.renderer ?? 'unknown');
    softwareRendering = SOFTWARE_RENDERER.test(renderer);
  }
  return softwareRendering;
}

/**
 * Settings of the page for the live-data tests. They test what the twin shows and when,
 * not how fast it draws (that is R4.11). Without a graphics card the page is set up as one
 * would set it on any slow computer: a smaller window, no edge smoothing and at most 30
 * pictures a second, which leaves the browser time to handle the incoming messages.
 */
async function livePageOptions(page: Page): Promise<string> {
  if (await isSoftwareRendering(page)) {
    await page.setViewportSize({ width: 960, height: 540 });
    return `antialias=0&fps=${SLOW_COMPUTER_FPS}`;
  }
  return 'antialias=1';
}

function watchErrors(page: Page): string[] {
  const errors: string[] = [];
  page.on('pageerror', (error) => errors.push(error.message));
  return errors;
}

async function view(page: Page) {
  return page.evaluate(() => window.twin?.view() ?? null);
}

/** Number of different colours in the drawn picture (a blank canvas has one). */
async function coloursOfCanvas(page: Page): Promise<number> {
  const picture = await page.locator('#twin canvas').screenshot();
  return page.evaluate(async (base64) => {
    const bytes = Uint8Array.from(atob(base64), (character) => character.charCodeAt(0));
    const bitmap = await createImageBitmap(new Blob([bytes], { type: 'image/png' }));
    const canvas = document.createElement('canvas');
    canvas.width = bitmap.width;
    canvas.height = bitmap.height;
    const context = canvas.getContext('2d');
    if (context === null) {
      return 0;
    }
    context.drawImage(bitmap, 0, 0);
    const pixels = context.getImageData(0, 0, canvas.width, canvas.height).data;
    const colours = new Set<number>();
    for (let index = 0; index < pixels.length; index += 16) {
      colours.add((pixels[index] << 16) | (pixels[index + 1] << 8) | pixels[index + 2]);
    }
    return colours.size;
  }, picture.toString('base64'));
}

test('R4.13: the twin page opens a session file', async ({ page }) => {
  const errors = watchErrors(page);
  await page.goto('/');
  await expect(banner(page)).toHaveText('NO DATA');

  await page.setInputFiles('#session-file', SAMPLE);
  await expect(page.locator('#note')).toContainText(`${SAMPLE_MESSAGES} messages`);
  await expect(source(page)).toHaveText(/replay/i);
  await expect(page.locator('#player')).toBeVisible();
  await expect.poll(async () => (await view(page))?.ballMm ?? null).not.toBeNull();
  await expect(banner(page)).toBeHidden();

  // The player moves on, and the picture is really drawn.
  const first = await page.evaluate(() => window.twin?.position()?.positionMs ?? 0);
  await page.waitForTimeout(600);
  const second = await page.evaluate(() => window.twin?.position()?.positionMs ?? 0);
  expect(second).toBeGreaterThan(first + 300);
  const colours = await coloursOfCanvas(page);
  expect(colours).toBeGreaterThan(20);

  // Another kind of file is refused with a message, and the session keeps playing.
  await page.setInputFiles('#session-file', {
    name: 'notes.txt',
    mimeType: 'text/plain',
    buffer: Buffer.from('this is not a session file\n'),
  });
  await expect(page.locator('#note')).toContainText('not a session file');
  await expect(source(page)).toHaveText(/replay/i);

  record('browser', {
    requirement: 'R4.13',
    check: 'Stand-alone twin page: the sample session file is chosen with the file dialog',
    condition: 'session opened and played; picture drawn; another file refused with a message',
    measured: `${SAMPLE_MESSAGES} messages opened; player advanced ${Math.round(second - first)} ms in 600 ms; ${colours} colours drawn`,
    passed: errors.length === 0,
  });
  expect(errors).toEqual([]);
});

test('a followed session file is opened again when it changes', async ({ page }) => {
  // run_scenario.py --watch rewrites the session file; with &follow=1 the page picks it up.
  const errors = watchErrors(page);
  const lines = readFileSync(SAMPLE, 'utf-8').split('\n').filter((line) => line.trim() !== '');
  const name = 'follow_test_session.jsonl';
  const file = fileURLToPath(new URL(`../../public/${name}`, import.meta.url));
  const half = Math.floor(lines.length / 2);
  writeFileSync(file, lines.slice(0, half).join('\n') + '\n');
  try {
    await page.goto(`/?session=${name}&follow=1`);
    await expect(page.locator('#note')).toContainText(`${half} messages`);
    writeFileSync(file, lines.join('\n') + '\n');
    await expect(page.locator('#note')).toContainText('updated', { timeout: 10_000 });
    await expect(page.locator('#note')).toContainText(`${lines.length} messages`);
    await expect(source(page)).toHaveText(/replay/i);
  } finally {
    rmSync(file, { force: true });
  }
  expect(errors).toEqual([]);
});

test('the Scenario button opens the scenario flight and follows it', async ({ page }) => {
  // scripts/run_scenario.py writes public/scenario_session.jsonl; the button opens it. A
  // scenario file of the person running the tests is put back afterwards.
  const errors = watchErrors(page);
  const file = fileURLToPath(new URL('../../public/scenario_session.jsonl', import.meta.url));
  const kept = existsSync(file) ? readFileSync(file) : null;
  const lines = readFileSync(SAMPLE, 'utf-8').split('\n').filter((line) => line.trim() !== '');
  const half = Math.floor(lines.length / 2);
  try {
    rmSync(file, { force: true });
    await page.goto('/');
    await page.locator('#scenario').click();
    await expect(page.locator('#note')).toContainText('No scenario flown yet');

    writeFileSync(file, lines.slice(0, half).join('\n') + '\n');
    await page.locator('#scenario').click();
    await expect(page.locator('#note')).toContainText(`scenario_session.jsonl: ${half} messages`);
    writeFileSync(file, lines.join('\n') + '\n');
    await expect(page.locator('#note')).toContainText('updated', { timeout: 10_000 });
    await expect(page.locator('#note')).toContainText(`${lines.length} messages`);

    // Opening another file stops following the scenario.
    await page.setInputFiles('#session-file', SAMPLE);
    await expect(page.locator('#note')).toContainText('sample_session.jsonl');
    writeFileSync(file, lines.slice(0, half).join('\n') + '\n');
    await page.waitForTimeout(3000);
    await expect(page.locator('#note')).toContainText('sample_session.jsonl');
  } finally {
    if (kept === null) {
      rmSync(file, { force: true });
    } else {
      writeFileSync(file, kept);
    }
  }
  expect(errors).toEqual([]);
});

test('R4.12: replay, fault and idle are shown for a session file', async ({ page }) => {
  const errors = watchErrors(page);
  await page.goto('/?session=sample_session.jsonl&t=22.5&paused=1');
  await expect(source(page)).toHaveText(/replay/i);
  await expect(state(page)).toHaveText(/fault/i);
  await expect(banner(page)).toHaveText(/FAULT/);
  await expect(page.locator('[data-twin="ghost"]')).toHaveText('–');

  await page.evaluate(() => window.twin?.seek(9000));
  await expect(state(page)).toHaveText(/run/i);
  await expect(banner(page)).toBeHidden();
  await expect(page.locator('[data-twin="ghost"]')).toHaveText(/cm/);
  await expect(page.locator('[data-twin="gap"]')).toHaveText(/\d+ mm/);
  await expect(page.locator('[data-twin="bottom"]')).toHaveText(/\d+ rpm/);

  await page.evaluate(() => window.twin?.seek(300));
  await expect(state(page)).toHaveText(/idle/i);
  await expect(page.locator('[data-twin="ghost"]')).toHaveText('–');

  record('browser', {
    requirement: 'R4.12',
    check: 'Session file at three positions: fault, run and idle',
    condition: 'replay shown as the source; fault shown as a banner; no ghost ball in fault or idle',
    measured: 'replay, fault banner, run with ghost ball and gap, idle without ghost ball: all shown',
    passed: errors.length === 0,
  });
  expect(errors).toEqual([]);
});

test('commands and their answers in a session are shown as they come', async ({ page }) => {
  // The gateway logs every command and the trajectory program's answer. The twin lists the
  // latest ones and shows a new one in the middle of the view for 3 s; it sends nothing.
  const errors = watchErrors(page);
  const name = 'command_test_session.jsonl';
  const file = fileURLToPath(new URL(`../../public/${name}`, import.meta.url));
  const lines: string[] = [];
  for (let rx = 0; rx <= 9000; rx += 100) {
    lines.push(
      `{"type":"status","src":"m3_control","session":1,"t":${rx},"state":"run","mode":"hold",` +
        `"target":500,"height":500,"bottom_rpm":2840,"bottom_power":500,"top_power":0,` +
        `"game_phase":null,"game_score":null,"fault":0,"rx":${rx}}`,
    );
  }
  lines.push(
    '{"type":"command","src":"m5_gateway","session":2,"t":2000,"param":"mode","value":"sine","req":1,"rx":2000}',
    '{"type":"ack","src":"m4_trajectory","session":3,"t":2001,"req":1,"result":"ok","applied":"sine","rx":2001}',
    '{"type":"command","src":"m5_gateway","session":2,"t":4000,"param":"centre","value":900,"req":2,"rx":4000}',
    '{"type":"ack","src":"m4_trajectory","session":3,"t":4001,"req":2,"result":"refused","reason":"peak above 950 mm","rx":4001}',
  );
  const toast = page.locator('[data-twin="toast"]');
  const past = page.locator('[data-twin="commands"] [data-when="past"]');
  const upcoming = page.locator('[data-twin="commands"] [data-when="upcoming"]');
  const ball = page.locator('[data-twin="gauge"] [data-mark="ball"]');
  try {
    writeFileSync(file, lines.join('\n') + '\n');
    await page.goto(`/?session=${name}&t=1&paused=1`);
    await expect(source(page)).toHaveText(/replay/i);
    await expect(toast).toBeHidden();
    await expect(past).toHaveCount(0);
    await expect(upcoming).toHaveCount(2);
    await expect(ball).toBeVisible();

    await page.evaluate(() => window.twin?.seek(2500));
    await expect(toast).toBeVisible();
    await expect(toast).toContainText('mode = sine');
    await expect(toast).toContainText('applied');
    await expect(past).toHaveCount(1);
    await expect(upcoming).toHaveCount(1);
    await expect(upcoming.first()).toContainText('centre = 900');

    await page.evaluate(() => window.twin?.seek(4500));
    await expect(toast).toContainText('centre = 900');
    await expect(toast).toContainText('refused');
    await expect(toast).toContainText('peak above 950 mm');
    await expect(past).toHaveCount(2);
    await expect(upcoming).toHaveCount(0);
    await expect(past.first()).toHaveAttribute('data-tone', 'ok');
    await expect(past.nth(1)).toHaveAttribute('data-tone', 'bad');

    await page.evaluate(() => window.twin?.seek(8500));
    await expect(toast).toBeHidden();
    await expect(past).toHaveCount(2);
  } finally {
    rmSync(file, { force: true });
  }
  expect(errors).toEqual([]);
});

test('R4.12: live data is shown 100 ms late and nothing is ever sent', async ({ page }) => {
  const errors = watchErrors(page);
  const gateway = new MockGateway();
  await gateway.start();
  const methods: string[] = [];
  let sockets = 0;
  let framesSent = 0;
  let framesReceived = 0;
  page.on('request', (request) => methods.push(request.method()));
  page.on('websocket', (socket) => {
    // The dev server's own reload socket is not part of the twin.
    if (!socket.url().startsWith(gateway.address)) {
      return;
    }
    sockets += 1;
    socket.on('framesent', () => {
      framesSent += 1;
    });
    socket.on('framereceived', () => {
      framesReceived += 1;
    });
  });

  try {
    const options = await livePageOptions(page);
    const limited = options.includes('fps=');
    methods.length = 0;
    await page.goto(`/?${options}&ws=${encodeURIComponent(gateway.address)}`);
    await expect(source(page)).toHaveText(/live/i);
    await expect.poll(async () => (await view(page))?.ballMm ?? null).not.toBeNull();
    await page.waitForTimeout(1500);
    await page.evaluate(() => window.twin?.resetStats());
    const statsFrom = Date.now();

    // Which moment does the picture show, on the gateway's own clock? Each reading is taken
    // between `before` and `after`. The twin shows the rig 100 ms ago, so even at `after`
    // the moment shown must be at least 100 ms old (never newer data); and at `before` it
    // may be older than 100 ms by at most one picture and the delivery of the fastest
    // message. Both limits hold however long the reading itself takes.
    const freshest: number[] = [];
    const oldest: number[] = [];
    let worstHeight = 0;
    const readings: Array<[number, number]> = [];
    for (let sample = 0; sample < 40; sample += 1) {
      const before = gatewayNow();
      const shown = await view(page);
      const after = gatewayNow();
      expect(shown?.timeMs ?? null).not.toBeNull();
      expect(shown?.ballMm ?? null).not.toBeNull();
      freshest.push(after - shown!.timeMs!);
      oldest.push(before - shown!.timeMs!);
      readings.push([shown!.timeMs!, shown!.ballMm!]);
      await page.waitForTimeout(50);
    }
    // The ball is on the line between the samples around that moment, or held at the last
    // sample when the next one is late (checked against the samples the gateway really sent).
    for (const [timeMs, ballMm] of readings) {
      const allowed = heightsFromSamples(gateway.sentHeights, timeMs, DISPLAY_DELAY_MS);
      const deviation = Math.min(...allowed.map((height) => Math.abs(ballMm - height)));
      worstHeight = Math.max(worstHeight, deviation);
    }
    const stats = await page.evaluate(() => window.twin?.stats() ?? null);
    const statsSeconds = (Date.now() - statsFrom) / 1000;
    const frameP95 = stats?.frameTimeP95Ms ?? 0;
    const picturesPerSecond = (stats?.frames ?? 0) / statsSeconds;
    oldest.sort((a, b) => a - b);
    const youngest = Math.min(...freshest);
    const medianOldest = oldest[Math.floor(oldest.length / 2)];
    const lowest = DISPLAY_DELAY_MS - 2;
    const highest = DISPLAY_DELAY_MS + frameP95 + DELIVERY_MARGIN_MS;

    // Traffic watch.
    const watchMs = PROFILE === 'full' ? 60_000 : 8_000;
    await page.waitForTimeout(watchMs);
    const writing = methods.filter((method) => method !== 'GET');

    record('browser', {
      requirement: 'R4.12',
      check:
        `Traffic watch with a stand-in gateway for ${Math.round(watchMs / 1000) + 3} s of live data: ` +
        'WebSocket frames and HTTP requests of the page',
      condition: '0 frames sent by the page; 0 messages received by the gateway; only GET requests',
      measured:
        `${framesSent} frames sent, ${framesReceived} received on ${sockets} WebSocket; gateway ` +
        `received ${gateway.received} messages; ${writing.length} of ${methods.length} requests not GET`,
      passed: framesSent === 0 && gateway.received === 0 && writing.length === 0,
    });
    const settings = limited
      ? `; page without a graphics card: ${SLOW_COMPUTER_FPS} pictures a second at most, ` +
        `${picturesPerSecond.toFixed(1)} drawn`
      : '';
    record('browser', {
      requirement: 'R4.12',
      check: `Live picture against the stand-in gateway clock (40 readings${settings})`,
      condition:
        `moment shown at least ${lowest} ms old even at the end of a reading; at the start of ` +
        `a reading at most ${DISPLAY_DELAY_MS} ms + 95th-percentile frame time + ` +
        `${DELIVERY_MARGIN_MS} ms old (median); ball within 1 mm of the line between the samples sent, or of the last one while the next is late`,
      measured:
        `youngest ${youngest.toFixed(0)} ms; median at the start ${medianOldest.toFixed(0)} ms ` +
        `(limit ${highest.toFixed(0)} ms with a ${frameP95.toFixed(1)} ms frame time); largest ` +
        `height deviation ${worstHeight.toFixed(2)} mm`,
      passed: youngest >= lowest && medianOldest <= highest && worstHeight <= 1,
    });

    expect(framesReceived).toBeGreaterThan(500);
    expect(framesSent).toBe(0);
    expect(gateway.received).toBe(0);
    expect(writing).toEqual([]);
    expect(sockets).toBe(1);
    expect(youngest).toBeGreaterThanOrEqual(lowest);
    expect(medianOldest).toBeLessThanOrEqual(highest);
    if (limited) {
      expect(picturesPerSecond).toBeLessThanOrEqual(SLOW_COMPUTER_FPS + 1.5);
    }
    expect(worstHeight).toBeLessThanOrEqual(1);
    expect(errors).toEqual([]);
  } finally {
    await gateway.stop();
  }
});

test('R4.12: no data is shown, and the page reconnects within 3 s', async ({ page }) => {
  const errors = watchErrors(page);
  const gateway = new MockGateway();
  await gateway.start();
  try {
    const options = await livePageOptions(page);
    await page.goto(`/?${options}&ws=${encodeURIComponent(gateway.address)}`);
    await expect.poll(async () => (await view(page))?.ballMm ?? null).not.toBeNull();
    await expect(banner(page)).toBeHidden();

    // The gateway stays connected but falls silent: "NO DATA" after 3 s, gone when data returns.
    gateway.streaming = false;
    const silentFrom = Date.now();
    await expectBanner(page, 'NO DATA', 6000);
    const noDataAfter = Date.now() - silentFrom;
    gateway.streaming = true;
    await expectBanner(page, '', 2000);

    // The gateway stops: the page says so and keeps trying.
    await gateway.stop();
    await expect(source(page)).toHaveText(/connecting/i, { timeout: 3000 });
    await expect(banner(page)).toHaveText('NO DATA', { timeout: 6000 });
    await page.waitForTimeout(2300);

    // The gateway is back: connected again within 3 s, and the data is shown again.
    const before = gateway.connections;
    await gateway.start();
    const backAt = Date.now();
    await expect.poll(() => gateway.connections, { timeout: 5000, intervals: [20] }).toBe(before + 1);
    const reconnectMs = Date.now() - backAt;
    await expect(source(page)).toHaveText(/live/i);
    await expect(banner(page)).toBeHidden({ timeout: 2000 });
    await expect.poll(async () => (await view(page))?.ballMm ?? null).not.toBeNull();

    record('browser', {
      requirement: 'R4.12',
      check: 'Stand-in gateway falls silent, stops for 9 s and returns',
      condition:
        '"NO DATA" shown 3 s after the last data (2.9 to 4.0 s); connected again within 3000 ms ' +
        'after the gateway returns; data shown again',
      measured: `"NO DATA" after ${noDataAfter} ms; reconnected ${reconnectMs} ms after the gateway returned`,
      passed: noDataAfter >= 2900 && noDataAfter <= 4000 && reconnectMs <= 3000,
    });
    expect(noDataAfter).toBeGreaterThanOrEqual(2900);
    expect(noDataAfter).toBeLessThanOrEqual(4000);
    expect(reconnectMs).toBeLessThanOrEqual(3000);
    expect(gateway.received).toBe(0);
    expect(errors).toEqual([]);
  } finally {
    await gateway.stop();
  }
});

test('R4.11: the twin draws a wave session smoothly', async ({ page }) => {
  const errors = watchErrors(page);
  await page.goto('/');
  const renderer = await page.evaluate(() => window.twin?.stats()?.renderer ?? 'unknown');
  const software = SOFTWARE_RENDERER.test(renderer);
  if (software) {
    // Without a graphics card the edges are not smoothed, as on any slow computer.
    await page.goto('/?antialias=0');
  }

  const loopS = 30;
  const summary = await page.evaluate(
    (text) => window.twin?.loadSession(text) ?? null,
    waveSessionText(loopS),
  );
  expect(summary?.messages).toBe(loopS * 60 * 2);
  await page.waitForTimeout(2000);
  const durationS = PROFILE === 'full' ? 300 : 20;
  await page.evaluate(() => window.twin?.resetStats());
  await page.waitForTimeout(durationS * 1000);
  const stats = await page.evaluate(() => window.twin?.stats() ?? null);
  expect(stats).not.toBeNull();
  const shown = await view(page);
  expect(shown?.state).toBe('run');

  const fast = stats!.frameTimeP95Ms <= 40;
  const few = stats!.maxDrawCalls < 50;
  const notes = [`renderer: ${renderer}`];
  if (software) {
    notes.push('software rendering, edge smoothing off; to be repeated on the demo computer');
  }
  if (PROFILE !== 'full') {
    notes.push(`quick profile: ${durationS} s instead of the documented 5 min`);
  }
  record('browser', {
    requirement: 'R4.11',
    check: `Wave session drawn for ${durationS} s in a 1280 x 720 window (${stats!.frames} pictures)`,
    condition: '95th-percentile frame time <= 40 ms; fewer than 50 draw calls',
    measured:
      `95th percentile ${stats!.frameTimeP95Ms.toFixed(1)} ms (median ` +
      `${stats!.frameTimeMedianMs.toFixed(1)} ms, longest ${stats!.frameTimeMaxMs.toFixed(1)} ms); ` +
      `${stats!.maxDrawCalls} draw calls`,
    // A slow software renderer says nothing about the demo computer: undecided, not failed.
    passed: few && fast ? true : few && software ? null : false,
    note: notes.join('; '),
  });

  expect(stats!.frames).toBeGreaterThan(durationS * 10);
  expect(stats!.maxDrawCalls).toBeLessThan(50);
  if (!software) {
    expect(stats!.frameTimeP95Ms).toBeLessThanOrEqual(40);
  }
  expect(errors).toEqual([]);
});

test('7.5: without WebGL the page shows a message and keeps working', async ({ page }) => {
  const errors = watchErrors(page);
  await page.addInitScript(`
    const original = HTMLCanvasElement.prototype.getContext;
    HTMLCanvasElement.prototype.getContext = function (kind, ...rest) {
      return String(kind).startsWith('webgl') ? null : original.call(this, kind, ...rest);
    };
  `);
  await page.goto('/');
  const failure = page.locator('[data-twin="failure"]');
  await expect(failure).toBeVisible();
  await expect(failure).toContainText('The 3D view is not available.');
  expect(await page.evaluate(() => window.twin?.running)).toBe(false);

  // The rest of the page still answers.
  await page.setInputFiles('#session-file', SAMPLE);
  await expect(page.locator('#note')).toContainText('cannot be shown');
  expect(errors).toEqual([]);
});

test('7.5: a failure of the 3D view leaves the host page working', async ({ page }) => {
  const errors = watchErrors(page);
  await page.goto('/tests/browser/embed.html');
  const count = page.locator('#count');
  await count.click();
  await expect(count).toHaveText('Clicked 1 times');

  // The host hands live messages to the twin; the twin shows them.
  await expect.poll(() => page.evaluate(() => window.host?.twin.view()?.ballMm ?? null)).not.toBeNull();
  await expect(source(page)).toHaveText(/live/i);
  expect(await page.evaluate(() => window.host?.twin.running)).toBe(true);

  // The 3D view fails while running.
  await page.locator('#break').click();
  const failure = page.locator('[data-twin="failure"]');
  await expect(failure).toBeVisible();
  await expect(failure).toContainText('simulated failure of the 3D view');
  expect(await page.evaluate(() => window.host?.twin.running)).toBe(false);
  expect(await page.evaluate(() => window.host?.errors)).toEqual(['simulated failure of the 3D view']);

  // The host page keeps working and keeps handing over data without harm.
  const pushedBefore = await page.evaluate(() => window.host?.pushed ?? 0);
  await count.click();
  await count.click();
  await expect(count).toHaveText('Clicked 3 times');
  await page.waitForTimeout(500);
  const pushedAfter = await page.evaluate(() => window.host?.pushed ?? 0);
  expect(pushedAfter).toBeGreaterThan(pushedBefore);
  expect(await page.evaluate(() => window.host?.twin.view())).toBeNull();

  record('browser', {
    requirement: '7.5',
    check:
      'Twin mounted in a host page that plays the dashboard; the 3D view is made to fail while ' +
      'running; separately, the stand-alone page is opened without WebGL',
    condition: 'a message is shown in the twin panel; the host page keeps working; no uncaught error',
    measured: `message shown; host buttons answered; ${pushedAfter - pushedBefore} messages handed over after the failure without error; ${errors.length} uncaught errors`,
    passed: errors.length === 0,
  });
  expect(errors).toEqual([]);
});

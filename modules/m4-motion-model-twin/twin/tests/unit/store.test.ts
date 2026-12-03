// What the twin shows at a moment: real ball, ghost ball, state, fault and "no data".

import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import { describe, expect, it } from 'vitest';

import { DEFAULT_CONFIG } from '../../src/config';
import { SessionError, parseSession } from '../../src/session';
import { RigStore } from '../../src/store';
import { parseMessage } from '../../src/wire';

function height(rx: number, value: number, valid = true): Record<string, unknown> {
  return {
    type: 'height',
    src: 'm2_vision',
    session: 1,
    t: rx,
    rx,
    raw: value,
    raw_valid: valid,
    filtered: value,
    valid,
  };
}

function status(rx: number, fields: Record<string, unknown> = {}): Record<string, unknown> {
  return {
    type: 'status',
    src: 'm3_control',
    session: 2,
    t: rx + 5000,
    rx,
    state: 'run',
    mode: 'sine',
    target: 500,
    height: 480,
    bottom_rpm: 2840,
    bottom_power: 660,
    top_power: 0,
    game_phase: null,
    game_score: null,
    fault: 0,
    ...fields,
  };
}

function ghost(rx: number, value: number): Record<string, unknown> {
  return { type: 'model_height', src: 'm4_model', session: 3, t: rx, rx, height: value };
}

function store(): RigStore {
  return new RigStore(DEFAULT_CONFIG);
}

describe('parseMessage', () => {
  it('reads the three messages the twin shows', () => {
    expect(parseMessage(height(10, 512))).toEqual({ kind: 'height', rx: 10, heightMm: 512 });
    expect(parseMessage(ghost(11, 498))).toEqual({ kind: 'model_height', rx: 11, heightMm: 498 });
    const parsed = parseMessage(status(12, { state: 'fault', fault: 3, top_power: 400 }));
    expect(parsed).toMatchObject({
      kind: 'status',
      rx: 12,
      status: { state: 'fault', mode: 'sine', bottomRpm: 2840, topPower: 400, fault: 3 },
    });
  });

  it('prefers the filtered height and falls back to the raw one', () => {
    const message = { ...height(1, 500), filtered: 503, raw: 498 };
    expect(parseMessage(message)).toMatchObject({ heightMm: 503 });
    expect(parseMessage({ ...message, valid: false })).toMatchObject({ heightMm: 498 });
    expect(parseMessage({ ...message, valid: false, raw_valid: false })).toMatchObject({
      heightMm: null,
    });
  });

  it('keeps other messages as "other" and rejects what is not a message', () => {
    expect(parseMessage({ type: 'heartbeat', rx: 5 })).toEqual({
      kind: 'other',
      rx: 5,
      type: 'heartbeat',
    });
    expect(parseMessage({ type: 'ack', rx: 5 })).toBeNull();
    for (const bad of [null, 7, 'text', [], {}, { type: 'status' }, { rx: 1 }, { type: '', rx: 1 }]) {
      expect(parseMessage(bad)).toBeNull();
    }
    expect(parseMessage({ type: 'status', rx: 1, state: 'run' })).toBeNull();
    expect(parseMessage({ type: 'model_height', rx: 1, height: 'high' })).toBeNull();
    expect(parseMessage({ type: 'height', rx: Number.NaN })).toBeNull();
  });
});

function sent(rx: number, req: number, param: string, value: unknown): Record<string, unknown> {
  return { type: 'command', src: 'm5_gateway', session: 1, t: rx, rx, param, value, req };
}

function answer(rx: number, req: number, fields: Record<string, unknown>): Record<string, unknown> {
  return { type: 'ack', src: 'm4_trajectory', session: 2, t: rx, rx, req, ...fields };
}

describe('commands and their answers', () => {
  it('reads a command and both kinds of answer', () => {
    expect(parseMessage(sent(10, 3, 'frequency', 0.3))).toEqual({
      kind: 'cmd',
      rx: 10,
      req: 3,
      param: 'frequency',
      value: '0.3',
    });
    expect(parseMessage(answer(11, 3, { result: 'ok', applied: 0.3 }))).toEqual({
      kind: 'ack',
      rx: 11,
      req: 3,
      accepted: true,
      detail: '0.3',
    });
    expect(parseMessage(answer(11, 4, { result: 'refused', reason: 'too fast' }))).toMatchObject({
      accepted: false,
      detail: 'too fast',
    });
    expect(parseMessage({ type: 'command', rx: 1, param: 'mode' })).toBeNull();
  });

  it('lists the latest commands and the next ones, oldest first, with their answers', () => {
    const rig = store();
    rig.ingest(status(0));
    rig.ingest(sent(1000, 1, 'mode', 'sine'));
    rig.ingest(answer(1001, 1, { result: 'ok', applied: 'sine' }));
    rig.ingest(sent(2000, 2, 'centre', 900));
    rig.ingest(answer(2001, 2, { result: 'refused', reason: 'peak above 950 mm' }));
    const summary = (t: number) =>
      rig
        .viewAt(t, 'replay')
        .commands.map((line) => [line.param, line.upcoming, line.accepted, line.detail, line.atS]);
    expect(summary(500)).toEqual([
      ['mode', true, null, '', 1],
      ['centre', true, null, '', 2],
    ]);
    expect(summary(1000)).toEqual([
      ['mode', false, null, '', 1],
      ['centre', true, null, '', 2],
    ]);
    expect(summary(2500)).toEqual([
      ['mode', false, true, 'sine', 1],
      ['centre', false, false, 'peak above 950 mm', 2],
    ]);
    expect(rig.viewAt(2500, 'replay').commands.map((line) => line.ageMs)).toEqual([1500, 500]);
    expect(rig.counts.cmd).toBe(2);
    expect(rig.counts.ack).toBe(2);
  });

  it('shows at most four earlier and three later commands, and forgets them with the samples', () => {
    const rig = store();
    for (let req = 1; req <= 12; req += 1) {
      rig.ingest(sent(req * 100, req, 'centre', 400 + req));
    }
    const lines = rig.viewAt(650, 'replay').commands;
    expect(lines.map((line) => [line.req, line.upcoming])).toEqual([
      [3, false],
      [4, false],
      [5, false],
      [6, false],
      [7, true],
      [8, true],
      [9, true],
    ]);
    rig.clear();
    expect(rig.viewAt(650, 'replay').commands).toEqual([]);
  });
});

describe('RigStore.viewAt', () => {
  it('shows "no data" before anything has arrived', () => {
    const view = store().viewAt(null, 'live');
    expect(view.noData).toBe(true);
    expect(view.ballMm).toBeNull();
    expect(view.state).toBeNull();
    expect(store().viewAt(1000, 'live').noData).toBe(true);
  });

  it('draws the real ball from the height messages, on the line between two samples', () => {
    const rig = store();
    rig.ingest(height(1000, 400));
    rig.ingest(height(1017, 404));
    rig.ingest(status(1005));
    const view = rig.viewAt(1008.5, 'live');
    expect(view.ballMm).toBeCloseTo(402, 9);
    expect(view.noData).toBe(false);
    expect(view.state).toBe('run');
    expect(view.targetMm).toBe(500);
    expect(view.bottomRpm).toBe(2840);
  });

  it('uses the height in status when no height message is available', () => {
    const rig = store();
    rig.ingest(status(1000, { height: 470 }));
    rig.ingest(status(1033, { height: 476 }));
    expect(rig.viewAt(1016.5, 'live').ballMm).toBeCloseTo(473, 9);
  });

  it('ignores invalid heights instead of drawing them', () => {
    const rig = store();
    rig.ingest(height(1000, 400));
    rig.ingest(height(1017, 9999, false));
    expect(rig.viewAt(1017, 'live').ballMm).toBe(400);
    expect(rig.counts.height).toBe(2);
  });

  it('shows the ghost ball only while the rig flies and the prediction is fresh', () => {
    const rig = store();
    rig.ingest(status(1000));
    rig.ingest(height(1000, 480));
    rig.ingest(ghost(1000, 470));
    rig.ingest(ghost(1033, 472));
    const flying = rig.viewAt(1016.5, 'live');
    expect(flying.ghostMm).toBeCloseTo(471, 9);
    expect(flying.gapMm).toBeCloseTo(-9, 9);

    // The prediction is older than ghostHideAfterMs: hidden.
    expect(rig.viewAt(1033 + DEFAULT_CONFIG.ghostHideAfterMs + 1, 'live').ghostMm).toBeNull();

    // In fault or idle there is no ghost ball, even with a fresh prediction.
    rig.ingest(status(1040, { state: 'fault', fault: 2 }));
    const fault = rig.viewAt(1041, 'live');
    expect(fault.ghostMm).toBeNull();
    expect(fault.fault).toBe(true);
    expect(fault.faultCode).toBe(2);
    rig.ingest(status(1060, { state: 'idle' }));
    expect(rig.viewAt(1061, 'live').ghostMm).toBeNull();
    expect(rig.viewAt(1061, 'live').fault).toBe(false);
  });

  it('hides the ghost ball without a status', () => {
    const rig = store();
    rig.ingest(height(1000, 480));
    rig.ingest(ghost(1000, 470));
    expect(rig.viewAt(1001, 'live').ghostMm).toBeNull();
  });

  it('shows "no data" when height and status are older than the limit', () => {
    const rig = store();
    rig.ingest(status(1000));
    rig.ingest(height(1000, 480));
    const limit = DEFAULT_CONFIG.noDataAfterMs;
    const held = rig.viewAt(1000 + limit, 'live');
    expect(held.noData).toBe(false);
    expect(held.ballMm).toBe(480);
    expect(held.ballAgeMs).toBe(limit);
    const gone = rig.viewAt(1000 + limit + 1, 'live');
    expect(gone.noData).toBe(true);
    expect(gone.ballMm).toBeNull();
    expect(gone.state).toBeNull();
    // Data returning ends "no data" at once.
    rig.ingest(status(9000));
    expect(rig.viewAt(9001, 'live').noData).toBe(false);
  });

  it('shows the zone game only in game mode', () => {
    const rig = store();
    rig.ingest(height(1000, 500));
    rig.ingest(status(1000, { game_zone: 2, game_in_zone: true }));
    expect(rig.viewAt(1001, 'live')).toMatchObject({
      gameActive: false,
      gameZone: null,
      gameInZone: null,
    });
    rig.ingest(
      status(1033, {
        mode: 'game',
        game_phase: 'playing',
        game_score: 4,
        game_zone: 3,
        game_in_zone: true,
      }),
    );
    expect(rig.viewAt(1034, 'live')).toMatchObject({
      gameActive: true,
      gamePhase: 'playing',
      gameScore: 4,
      gameZone: 3,
      gameInZone: true,
    });
    // A control board that does not send the zone yet: shown as not known.
    rig.ingest(status(1066, { mode: 'game', game_phase: 'playing', game_score: 4 }));
    expect(rig.viewAt(1067, 'live')).toMatchObject({ gameZone: null, gameInZone: null });
  });

  it('starts again when the gateway restarts (receive time jumps back)', () => {
    const rig = store();
    rig.ingest(height(500000, 300));
    rig.ingest(status(500010));
    const result = rig.ingest(height(120, 700));
    expect(result).toEqual({ rx: 120, restarted: true });
    expect(rig.gatewayRestarts).toBe(1);
    expect(rig.viewAt(130, 'live').ballMm).toBe(700);
    expect(rig.viewAt(130, 'live').state).toBeNull();
    expect(rig.lastTime).toBe(120);
  });

  it('counts unusable messages and keeps working', () => {
    const rig = store();
    expect(rig.ingest('garbage')).toBeNull();
    expect(rig.ingest({ type: 'status', rx: 5 })).toBeNull();
    expect(rig.counts.unusable).toBe(2);
    rig.ingest(height(10, 400));
    expect(rig.viewAt(10, 'live').ballMm).toBe(400);
  });

  it('forgets old live samples but keeps showing the newest', () => {
    const rig = store();
    for (let index = 0; index < 2000; index += 1) {
      rig.ingest(height(index * 17, 400 + index));
    }
    rig.trim(2000 * 17);
    expect(rig.viewAt(1999 * 17, 'live').ballMm).toBe(400 + 1999);
    expect(rig.viewAt(100, 'live').ballMm).toBeNull();
  });
});

describe('session files', () => {
  const samplePath = fileURLToPath(
    new URL('../../public/sample_session.jsonl', import.meta.url),
  );

  it('reads the sample session written by the Python programs without a single unusable line', () => {
    const parsed = parseSession(readFileSync(samplePath, 'utf-8'));
    expect(parsed.skipped).toBe(0);
    const rig = store();
    for (const message of parsed.messages) {
      rig.ingest(message);
    }
    expect(rig.counts.unusable).toBe(0);
    expect(rig.counts.other).toBe(0);
    expect(rig.counts.height).toBeGreaterThan(1000);
    expect(rig.counts.status).toBeGreaterThan(500);
    expect(rig.counts.model_height).toBeGreaterThan(400);

    // Every state of the rig occurs in the sample, and the ghost ball flies with the real one.
    const first = rig.firstTime!;
    const last = rig.lastTime!;
    const states = new Set<string>();
    let withGhost = 0;
    for (let t = first; t <= last; t += 50) {
      const view = rig.viewAt(t, 'replay');
      expect(view.noData).toBe(false);
      if (view.state !== null) {
        states.add(view.state);
      }
      if (view.ghostMm !== null) {
        withGhost += 1;
        // The predictor restarts when the gap exceeds 10 cm, so a larger gap is never shown
        // for long (the margin covers the time between two messages).
        expect(Math.abs(view.gapMm!)).toBeLessThan(130);
      }
    }
    expect([...states].sort()).toEqual(['fault', 'idle', 'launch', 'run']);
    expect(withGhost).toBeGreaterThan(300);
  });

  it('sorts by receive time and skips lines that are not messages', () => {
    const text = [
      JSON.stringify(height(30, 3)),
      'not json',
      JSON.stringify(height(10, 1)),
      '',
      JSON.stringify({ type: 'status' }),
      '[1,2]',
      JSON.stringify(height(20, 2)),
    ].join('\n');
    const parsed = parseSession(text);
    expect(parsed.skipped).toBe(3);
    expect(parsed.messages.map((message) => message.rx)).toEqual([10, 20, 30]);
  });

  it('refuses a file without any message', () => {
    expect(() => parseSession('hello\nworld\n')).toThrow(SessionError);
    expect(() => parseSession('')).toThrow(SessionError);
  });
});

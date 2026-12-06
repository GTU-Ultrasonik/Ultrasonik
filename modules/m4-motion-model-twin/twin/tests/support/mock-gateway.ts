// A stand-in for the gateway in the browser tests: a WebSocket server that forwards
// messages with its own receive time, as the real gateway does, and counts everything a
// page transmits to it (which must be nothing). Like the real gateway (documentation,
// Section 8.3), it forwards live data at most 30 times a second per message type.

import { performance } from 'node:perf_hooks';

import { WebSocketServer } from 'ws';

/** The gateway's clock is unrelated to the page's clock, as on the real system. */
const CLOCK_OFFSET_MS = 7_654_321;

export function gatewayNow(): number {
  return performance.now() + CLOCK_OFFSET_MS;
}

/** Height of the simulated ball at a gateway time (a slow sine wave), in mm. */
export function waveHeight(rxMs: number): number {
  return 500 + 180 * Math.sin((rxMs / 1000) * 2 * Math.PI * 0.2);
}

export function heightMessage(rx: number, heightMm: number): Record<string, unknown> {
  return {
    type: 'height',
    src: 'm2_vision',
    session: 11,
    t: Math.round(rx),
    rx,
    raw: heightMm,
    raw_valid: true,
    filtered: heightMm,
    velocity: 0,
    valid: true,
    bridged: false,
    frame: Math.round(rx / 16.7),
    capture_us: Math.round(rx * 1000),
    fps: 60,
  };
}

export function statusMessage(
  rx: number,
  heightMm: number,
  fields: Record<string, unknown> = {},
): Record<string, unknown> {
  return {
    type: 'status',
    src: 'm3_control',
    session: 12,
    t: Math.round(rx),
    rx,
    state: 'run',
    mode: 'sine',
    target: Math.round(heightMm),
    height: Math.round(heightMm),
    bottom_rpm: 2840,
    bottom_power: 660,
    top_power: 0,
    game_phase: null,
    game_score: null,
    fault: 0,
    ...fields,
  };
}

export function modelHeightMessage(rx: number, heightMm: number): Record<string, unknown> {
  return { type: 'model_height', src: 'm4_model', session: 13, t: Math.round(rx), rx, height: heightMm };
}

/** A session of a sine wave as the gateway would log it: text of a session file. */
export function waveSessionText(durationS: number): string {
  const lines: string[] = [];
  const frames = Math.round(durationS * 60);
  for (let frame = 0; frame < frames; frame += 1) {
    const rx = Math.round((frame * 1000) / 60);
    const height = waveHeight(rx);
    lines.push(JSON.stringify(heightMessage(rx, Math.round(height))));
    if (frame % 2 === 0) {
      lines.push(JSON.stringify(statusMessage(rx + 1, height)));
      lines.push(JSON.stringify(modelHeightMessage(rx + 2, Math.round(height - 12))));
    }
  }
  return `${lines.join('\n')}\n`;
}

/** Live data forwarded to browsers: at most this many messages a second per type. */
export const FORWARD_RATE_HZ = 30;

/**
 * Heights a page may show at gateway time `t`, from the samples that were really sent: the
 * last sample before `t` (held while the next one has not arrived, or when the two are more
 * than `maxGapMs` apart: the twin never draws motion it has not received), and the point on
 * the line between the two samples around `t` when they are at most `maxGapMs` apart.
 * Under load the gateway's own timer runs late, so samples are not always 33 ms apart.
 */
export function heightsFromSamples(
  samples: ReadonlyArray<[number, number]>,
  t: number,
  maxGapMs: number,
): number[] {
  let index = -1;
  for (let i = 0; i < samples.length && samples[i][0] <= t; i += 1) {
    index = i;
  }
  if (index < 0) {
    return [];
  }
  const [before, value] = samples[index];
  const heights = [value];
  if (index + 1 < samples.length) {
    const [after, next] = samples[index + 1];
    const gap = after - before;
    if (gap > 0 && gap <= maxGapMs) {
      heights.push(value + ((next - value) * (t - before)) / gap);
    }
  }
  return heights;
}

export class MockGateway {
  private server: WebSocketServer | null = null;
  private timer: ReturnType<typeof setInterval> | null = null;
  port = 0;
  /** Connections accepted so far. */
  connections = 0;
  /** Messages received from pages. A twin page must never cause one. */
  received = 0;
  /** Messages forwarded to pages. */
  forwarded = 0;
  /** False while the gateway is connected but silent. */
  streaming = true;
  /** Every height forwarded, as [receive time, height]: what the page could draw from. */
  readonly sentHeights: Array<[number, number]> = [];

  /** Starts listening (on the same port as before, after a stop). */
  async start(): Promise<void> {
    await new Promise<void>((resolve, reject) => {
      const server = new WebSocketServer({ host: '127.0.0.1', port: this.port });
      server.once('listening', () => {
        const address = server.address();
        if (typeof address === 'object' && address !== null) {
          this.port = address.port;
        }
        resolve();
      });
      server.once('error', reject);
      server.on('connection', (socket) => {
        this.connections += 1;
        socket.on('message', () => {
          this.received += 1;
        });
      });
      this.server = server;
    });
    this.timer = setInterval(() => this.forward(), 1000 / FORWARD_RATE_HZ);
  }

  get address(): string {
    return `ws://127.0.0.1:${this.port}/`;
  }

  private forward(): void {
    if (this.server === null || !this.streaming) {
      return;
    }
    const rx = Math.round(gatewayNow() * 10) / 10;
    const height = waveHeight(rx);
    this.sentHeights.push([rx, height]);
    const messages = [
      heightMessage(rx, height),
      statusMessage(rx, height),
      modelHeightMessage(rx, height - 12),
    ];
    for (const client of this.server.clients) {
      if (client.readyState === client.OPEN) {
        for (const message of messages) {
          client.send(JSON.stringify(message));
          this.forwarded += 1;
        }
      }
    }
  }

  /** Stops the gateway: every connection is cut. */
  async stop(): Promise<void> {
    if (this.timer !== null) {
      clearInterval(this.timer);
      this.timer = null;
    }
    const server = this.server;
    this.server = null;
    if (server === null) {
      return;
    }
    for (const client of server.clients) {
      client.terminate();
    }
    await new Promise<void>((resolve) => server.close(() => resolve()));
  }
}

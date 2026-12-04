// The live connection of the stand-alone page: it only listens, and it comes back by
// itself within three seconds after the gateway is reachable again (R4.12).

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { DEFAULT_CONFIG } from '../../src/config';
import type { LinkState } from '../../src/hud';
import { connectLive, type ListenOnlySocket, type LiveCounters } from '../../src/live';
import { record } from '../support/results';

type Failure = 'refuse' | 'hang';

/** A gateway that can be switched off and on, and the sockets the twin opens to it. */
class FakeGateway {
  available = true;
  failure: Failure = 'refuse';
  openDelayMs = 20;
  sockets: FakeSocket[] = [];
  /** Calls of a transmitting method on any socket. There must never be one. */
  transmitted = 0;

  readonly create = (): ListenOnlySocket => {
    const socket = new FakeSocket(this);
    this.sockets.push(socket);
    if (this.available) {
      setTimeout(() => socket.open(), this.openDelayMs);
    } else if (this.failure === 'refuse') {
      setTimeout(() => socket.fail(), 2);
    }
    return socket;
  };

  /** The gateway stops: every open connection is closed. */
  stop(): void {
    this.available = false;
    for (const socket of this.sockets) {
      socket.drop();
    }
  }
}

class FakeSocket implements ListenOnlySocket {
  onopen: ((event: unknown) => void) | null = null;
  onmessage: ((event: { data: unknown }) => void) | null = null;
  onclose: ((event: unknown) => void) | null = null;
  onerror: ((event: unknown) => void) | null = null;
  isOpen = false;
  closedByTwin = false;

  constructor(private readonly gateway: FakeGateway) {}

  // Not part of ListenOnlySocket: present on a real WebSocket, so a call would be a command path.
  send(): void {
    this.gateway.transmitted += 1;
  }

  open(): void {
    if (this.closedByTwin || !this.gateway.available) {
      return;
    }
    this.isOpen = true;
    this.onopen?.({});
  }

  fail(): void {
    if (this.closedByTwin) {
      return;
    }
    this.onerror?.({});
    this.onclose?.({});
  }

  drop(): void {
    if (this.isOpen && !this.closedByTwin) {
      this.isOpen = false;
      this.onclose?.({});
    }
  }

  deliver(data: unknown): void {
    this.onmessage?.({ data });
  }

  close(): void {
    this.closedByTwin = true;
    this.isOpen = false;
  }
}

function start(gateway: FakeGateway): {
  links: LinkState[];
  messages: unknown[];
  counters: LiveCounters;
  close: () => void;
} {
  const links: LinkState[] = [];
  const messages: unknown[] = [];
  const counters: LiveCounters = { connections: 0, messages: 0, unreadable: 0 };
  const connection = connectLive(
    'ws://gateway.test/',
    (message) => messages.push(message),
    (link) => links.push(link),
    DEFAULT_CONFIG,
    gateway.create,
    counters,
  );
  return { links, messages, counters, close: () => connection.close() };
}

beforeEach(() => {
  vi.useFakeTimers();
});

afterEach(() => {
  vi.useRealTimers();
});

describe('connectLive', () => {
  it('connects, reports the link and hands on every JSON message', () => {
    const gateway = new FakeGateway();
    const live = start(gateway);
    expect(live.links).toEqual(['connecting']);
    vi.advanceTimersByTime(25);
    expect(live.links).toEqual(['connecting', 'open']);
    gateway.sockets[0].deliver('{"type":"status","rx":5}');
    gateway.sockets[0].deliver('not json');
    gateway.sockets[0].deliver(new ArrayBuffer(4));
    expect(live.messages).toEqual([{ type: 'status', rx: 5 }]);
    expect(live.counters).toEqual({ connections: 1, messages: 1, unreadable: 2 });
    live.close();
    expect(live.links[live.links.length - 1]).toBe('none');
  });

  it('stops for good when it is closed', () => {
    const gateway = new FakeGateway();
    const live = start(gateway);
    vi.advanceTimersByTime(25);
    live.close();
    gateway.stop();
    vi.advanceTimersByTime(60000);
    expect(gateway.sockets).toHaveLength(1);
    gateway.sockets[0].deliver('{"type":"status","rx":5}');
    expect(live.messages).toEqual([]);
  });

  it('gives up an attempt that neither opens nor fails, and tries again', () => {
    const gateway = new FakeGateway();
    gateway.available = false;
    gateway.failure = 'hang';
    const live = start(gateway);
    vi.advanceTimersByTime(DEFAULT_CONFIG.connectTimeoutMs + DEFAULT_CONFIG.reconnectDelayMs + 5);
    expect(gateway.sockets).toHaveLength(2);
    expect(gateway.sockets[0].closedByTwin).toBe(true);
    live.close();
  });

  it('is connected again within 3 s after the gateway returns, whenever that happens', () => {
    let worst = 0;
    let cases = 0;
    for (const failure of ['refuse', 'hang'] as const) {
      for (let downFor = 40; downFor <= 6000; downFor += 37) {
        const gateway = new FakeGateway();
        gateway.failure = failure;
        const live = start(gateway);
        vi.advanceTimersByTime(1000);
        expect(live.counters.connections).toBe(1);

        gateway.stop();
        vi.advanceTimersByTime(downFor);
        expect(live.counters.connections).toBe(1);

        gateway.available = true;
        let waited = 0;
        while (live.counters.connections < 2 && waited < 10000) {
          vi.advanceTimersByTime(1);
          waited += 1;
        }
        worst = Math.max(worst, waited);
        cases += 1;
        expect(waited, `${failure}, down for ${downFor} ms`).toBeLessThanOrEqual(3000);
        expect(live.links[live.links.length - 1]).toBe('open');
        expect(gateway.transmitted).toBe(0);
        live.close();
      }
    }
    record('unit', {
      requirement: 'R4.12',
      check:
        `Reconnection of the live page with a simulated gateway: ${cases} outages of 40 ms to ` +
        '6 s, with refused and with unanswered connection attempts',
      condition: 'connected again within 3000 ms after the gateway is reachable; nothing transmitted',
      measured: `slowest reconnection ${worst} ms; 0 transmissions`,
      passed: worst <= 3000,
    });
  });
});

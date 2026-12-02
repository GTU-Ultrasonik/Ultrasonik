// Live data for the stand-alone twin page: a WebSocket to the gateway that is only read.
//
// Inside the shared web application the dashboard owns the connection and hands every
// received message to the twin, so this file is not used there.
//
// The connection is listen-only: nothing in this file writes to the socket. When the
// connection is lost it is opened again by itself, well within three seconds.

import type { TwinConfig } from './config';
import type { LinkState } from './hud';

/** The part of the browser's WebSocket that the twin uses: events only, nothing to transmit. */
export interface ListenOnlySocket {
  onopen: ((event: unknown) => void) | null;
  onmessage: ((event: { data: unknown }) => void) | null;
  onclose: ((event: unknown) => void) | null;
  onerror: ((event: unknown) => void) | null;
  close(): void;
}

export type SocketFactory = (url: string) => ListenOnlySocket;

export interface LiveConnection {
  /** Stops listening and stops reconnecting. */
  close(): void;
}

export interface LiveCounters {
  connections: number;
  messages: number;
  unreadable: number;
}

export function connectLive(
  url: string,
  onMessage: (message: unknown) => void,
  onLink: (state: LinkState) => void,
  config: Pick<TwinConfig, 'reconnectDelayMs' | 'connectTimeoutMs'>,
  createSocket: SocketFactory = (address) => new WebSocket(address) as unknown as ListenOnlySocket,
  counters: LiveCounters = { connections: 0, messages: 0, unreadable: 0 },
): LiveConnection {
  let socket: ListenOnlySocket | null = null;
  let closed = false;
  let retryTimer: ReturnType<typeof setTimeout> | null = null;
  let openTimer: ReturnType<typeof setTimeout> | null = null;

  const clearTimers = (): void => {
    if (retryTimer !== null) {
      clearTimeout(retryTimer);
      retryTimer = null;
    }
    if (openTimer !== null) {
      clearTimeout(openTimer);
      openTimer = null;
    }
  };

  const release = (current: ListenOnlySocket): void => {
    current.onopen = null;
    current.onmessage = null;
    current.onclose = null;
    current.onerror = null;
    try {
      current.close();
    } catch {
      // Closing a socket that never opened may fail; there is nothing to do about it.
    }
  };

  const scheduleRetry = (): void => {
    if (closed || retryTimer !== null) {
      return;
    }
    onLink('closed');
    retryTimer = setTimeout(() => {
      retryTimer = null;
      open();
    }, config.reconnectDelayMs);
  };

  const open = (): void => {
    if (closed) {
      return;
    }
    onLink('connecting');
    let current: ListenOnlySocket;
    try {
      current = createSocket(url);
    } catch {
      scheduleRetry();
      return;
    }
    socket = current;
    const lost = (): void => {
      if (socket !== current) {
        return;
      }
      socket = null;
      if (openTimer !== null) {
        clearTimeout(openTimer);
        openTimer = null;
      }
      release(current);
      scheduleRetry();
    };
    // An attempt that neither opens nor fails in time is given up and repeated.
    openTimer = setTimeout(lost, config.connectTimeoutMs);
    current.onopen = () => {
      if (openTimer !== null) {
        clearTimeout(openTimer);
        openTimer = null;
      }
      counters.connections += 1;
      onLink('open');
    };
    current.onmessage = (event) => {
      if (typeof event.data !== 'string') {
        counters.unreadable += 1;
        return;
      }
      let message: unknown;
      try {
        message = JSON.parse(event.data);
      } catch {
        counters.unreadable += 1;
        return;
      }
      counters.messages += 1;
      onMessage(message);
    };
    current.onclose = lost;
    current.onerror = lost;
  };

  open();

  return {
    close(): void {
      closed = true;
      clearTimers();
      if (socket !== null) {
        release(socket);
        socket = null;
      }
      onLink('none');
    },
  };
}

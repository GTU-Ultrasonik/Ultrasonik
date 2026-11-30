// WebSocket to the gateway with automatic reconnection (R5.7: live again within 3 s).
import type { ServerFrame } from "./types";

export type ConnState = "connecting" | "open" | "closed";

export class Connection {
  private ws: WebSocket | null = null;
  private retryTimer: number | undefined;
  state: ConnState = "connecting";

  constructor(
    private url: string,
    private onFrame: (f: ServerFrame) => void,
    private onState: (s: ConnState) => void,
    private retryMs = 500,
  ) {}

  start(): void {
    this.open();
  }

  private setState(s: ConnState): void {
    this.state = s;
    this.onState(s);
  }

  private open(): void {
    this.setState("connecting");
    let ws: WebSocket;
    try {
      ws = new WebSocket(this.url);
    } catch {
      this.scheduleRetry();
      return;
    }
    this.ws = ws;
    ws.onopen = () => this.setState("open");
    ws.onmessage = (ev) => {
      let frame: ServerFrame;
      try {
        frame = JSON.parse(ev.data as string) as ServerFrame;
      } catch {
        return;
      }
      this.onFrame(frame);
    };
    ws.onclose = () => {
      if (this.ws === ws) {
        this.ws = null;
        this.setState("closed");
        this.scheduleRetry();
      }
    };
    ws.onerror = () => ws.close();
  }

  private scheduleRetry(): void {
    window.clearTimeout(this.retryTimer);
    this.retryTimer = window.setTimeout(() => this.open(), this.retryMs);
  }

  send(obj: Record<string, unknown>): boolean {
    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      this.ws.send(JSON.stringify(obj));
      return true;
    }
    return false;
  }
}

export function defaultUrl(): string {
  const q = new URLSearchParams(location.search).get("ws");
  if (q) return q;
  const proto = location.protocol === "https:" ? "wss:" : "ws:";
  return `${proto}//${location.host}/ws`;
}

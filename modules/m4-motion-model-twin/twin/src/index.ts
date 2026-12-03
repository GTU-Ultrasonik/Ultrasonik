// Entry point for a web application that shows the twin.
//
//     import { mountTwin } from '.../twin/src';
//
//     const twin = mountTwin(document.getElementById('twin-panel'));
//     socket.onmessage = (event) => twin.push(JSON.parse(event.data));
//
// `mountTwin` is the twin's own error boundary: it never throws into the page that calls
// it. If the 3D view cannot start, or fails later, the panel shows a message and every
// method of the returned handle becomes harmless, so the rest of the page keeps working.
//
// The handle offers no way to send anything: the twin only reads data.

import { showFailure } from './hud';
import type { LinkState } from './hud';
import type { RigView, SourceKind } from './store';
import { Twin, type SessionSummary, type TwinOptions, type TwinStats } from './twin';

export type { TwinConfig } from './config';
export { Dimensions, loadDimensions } from './dimensions';
export type { LinkState } from './hud';
export { SessionError } from './session';
export type { RigView, SourceKind } from './store';
export type { SessionSummary, TwinOptions, TwinStats } from './twin';

export interface TwinHandle {
  /** False once the 3D view has stopped because of an error. */
  readonly running: boolean;
  /** Hands the twin one live message as forwarded by the gateway (a parsed JSON object). */
  push(message: unknown): void;
  /** Says whether the pushed data comes from the rig ('live') or from a replay. */
  setSource(source: SourceKind): void;
  /** Shows the state of the connection the data arrives on. */
  setLink(link: LinkState): void;
  /** Opens the text of a session file and plays it. Throws SessionError for another file. */
  loadSession(text: string): SessionSummary;
  /** Player of the opened session file. */
  play(): void;
  pause(): void;
  seek(positionMs: number): void;
  setSpeed(speed: number): void;
  /** Position and length of the opened session in ms, or `null` without a session. */
  position(): { positionMs: number; durationMs: number; playing: boolean } | null;
  /** What the last drawn picture shows, or `null` when the view has stopped. */
  view(): RigView | null;
  stats(): TwinStats | null;
  resetStats(): void;
  /** Close-up view that follows the ball (true) or the whole rig (false). Only the camera. */
  setCloseUp(on: boolean): void;
  /** Removes the twin from the page. */
  dispose(): void;
}

export function mountTwin(container: HTMLElement, options: TwinOptions = {}): TwinHandle {
  let twin: Twin | null = null;
  try {
    twin = new Twin(container, options);
  } catch (error) {
    showFailure(container, error);
    try {
      options.onError?.(error instanceof Error ? error : new Error(String(error)));
    } catch {
      // A failing error handler of the host page must not escape.
    }
  }

  const alive = (): Twin | null => (twin !== null && !twin.failed ? twin : null);

  return {
    get running(): boolean {
      return alive() !== null;
    },
    push(message: unknown): void {
      alive()?.push(message);
    },
    setSource(source: SourceKind): void {
      alive()?.setSource(source);
    },
    setLink(link: LinkState): void {
      alive()?.setLink(link);
    },
    loadSession(text: string): SessionSummary {
      const current = alive();
      if (current === null) {
        return { messages: 0, skippedLines: 0, durationMs: 0 };
      }
      return current.loadSession(text);
    },
    play(): void {
      const replay = alive()?.replay;
      if (replay) {
        replay.playing = true;
      }
    },
    pause(): void {
      const replay = alive()?.replay;
      if (replay) {
        replay.playing = false;
      }
    },
    seek(positionMs: number): void {
      alive()?.replay?.seek(positionMs);
    },
    setSpeed(speed: number): void {
      const replay = alive()?.replay;
      if (replay && Number.isFinite(speed) && speed > 0) {
        replay.speed = speed;
      }
    },
    position(): { positionMs: number; durationMs: number; playing: boolean } | null {
      const replay = alive()?.replay;
      return replay
        ? { positionMs: replay.position, durationMs: replay.durationMs, playing: replay.playing }
        : null;
    },
    view(): RigView | null {
      return alive()?.getView() ?? null;
    },
    stats(): TwinStats | null {
      return alive()?.getStats() ?? null;
    },
    resetStats(): void {
      alive()?.resetStats();
    },
    setCloseUp(on: boolean): void {
      alive()?.setCloseUp(on);
    },
    dispose(): void {
      twin?.dispose();
      twin = null;
    },
  };
}

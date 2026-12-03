// Everything the twin knows about the rig: the samples it received, ordered by the
// gateway's receive time, and the picture of the rig at one moment (`viewAt`).

import type { TwinConfig } from './config';
import { NumberTimeline, RecordTimeline } from './timeline';
import {
  MODE_GAME,
  STATE_FAULT,
  STATE_LAUNCH,
  STATE_RUN,
  parseMessage,
  type StatusSample,
} from './wire';

export type SourceKind = 'live' | 'replay';

/** One command as it looks at a moment: sent, and maybe answered by then. */
export interface CommandLine {
  req: number;
  param: string;
  value: string;
  /** Time since the command arrived, in ms. */
  ageMs: number;
  /** `null` while no answer has arrived by the moment shown. */
  accepted: boolean | null;
  /** The applied value, or the reason of a refusal. */
  detail: string;
}

interface CommandRecord {
  rx: number;
  req: number;
  param: string;
  value: string;
  ackRx: number | null;
  accepted: boolean | null;
  detail: string;
}

/** How many commands the view lists. */
export const COMMANDS_SHOWN = 5;

/** The picture of the rig at one moment: everything the scene and the labels show. */
export interface RigView {
  source: SourceKind;
  /** Gateway time of the picture in ms, or `null` before any data. */
  timeMs: number | null;
  /** Neither a height nor a status is recent enough: the rig is shown as "No data". */
  noData: boolean;
  /** State of the control board (idle, launch, run, fault), or `null` when unknown. */
  state: string | null;
  mode: string | null;
  fault: boolean;
  faultCode: number;
  /** Height of the real ball's centre in mm, or `null` when unknown. */
  ballMm: number | null;
  /** Age of the sample the ball is drawn from, in ms. */
  ballAgeMs: number | null;
  /** Height of the ghost ball in mm, or `null` when there is none to show. */
  ghostMm: number | null;
  /** ghost - ball in mm, when both are shown. */
  gapMm: number | null;
  targetMm: number | null;
  bottomRpm: number | null;
  /** Applied power of the top blower in per mille. */
  topPower: number | null;
  /** True in game mode; the LED display is dimmed otherwise. */
  gameActive: boolean;
  gamePhase: string | null;
  gameScore: number | null;
  /** Game level of the ball, 1 (lowest) to the number of levels, or `null`. */
  ballLevel: number | null;
  /** The latest commands up to this moment, newest first. */
  commands: CommandLine[];
}

export const EMPTY_VIEW: RigView = {
  source: 'live',
  timeMs: null,
  noData: true,
  state: null,
  mode: null,
  fault: false,
  faultCode: 0,
  ballMm: null,
  ballAgeMs: null,
  ghostMm: null,
  gapMm: null,
  targetMm: null,
  bottomRpm: null,
  topPower: null,
  gameActive: false,
  gamePhase: null,
  gameScore: null,
  ballLevel: null,
  commands: [],
};

/** Game level (1 = lowest) of a height when the usable range is split into equal levels. */
export function levelOf(heightMm: number, minMm: number, maxMm: number, levels: number): number {
  const share = (heightMm - minMm) / (maxMm - minMm);
  return Math.min(levels, Math.max(1, Math.floor(share * levels) + 1));
}

export class RigStore {
  private readonly heights = new NumberTimeline();
  private readonly statusHeights = new NumberTimeline();
  private readonly ghosts = new NumberTimeline();
  private readonly statuses = new RecordTimeline<StatusSample>();
  /** Commands ordered by arrival; answers are joined to them by request number. */
  private commandLog: CommandRecord[] = [];
  private newestRx: number | null = null;
  private oldestRx: number | null = null;

  /** Messages taken in, by kind. */
  readonly counts = {
    height: 0,
    status: 0,
    model_height: 0,
    cmd: 0,
    ack: 0,
    other: 0,
    unusable: 0,
  };
  /** How often the gateway's receive time jumped back (the gateway restarted). */
  gatewayRestarts = 0;

  constructor(
    private readonly config: TwinConfig,
    private readonly levels: number,
  ) {}

  get firstTime(): number | null {
    return this.oldestRx;
  }

  get lastTime(): number | null {
    return this.newestRx;
  }

  /**
   * Takes in one forwarded message. Returns its receive time, or `null` when the message
   * was not usable. `restarted` is set when the message belongs to a restarted gateway.
   */
  ingest(message: unknown): { rx: number; restarted: boolean } | null {
    const event = parseMessage(message);
    if (event === null) {
      this.counts.unusable += 1;
      return null;
    }
    let restarted = false;
    if (
      this.newestRx !== null &&
      event.rx < this.newestRx - this.config.gatewayRestartBackstepMs
    ) {
      // The gateway's clock started again: what was kept about the old one is forgotten.
      this.clearSamples();
      this.gatewayRestarts += 1;
      restarted = true;
    }
    if (this.newestRx === null || event.rx > this.newestRx) {
      this.newestRx = event.rx;
    }
    if (this.oldestRx === null || event.rx < this.oldestRx) {
      this.oldestRx = event.rx;
    }
    this.counts[event.kind] += 1;
    switch (event.kind) {
      case 'height':
        if (event.heightMm !== null) {
          this.heights.add(event.rx, event.heightMm);
        }
        break;
      case 'status':
        this.statuses.add(event.rx, event.status);
        if (event.status.heightMm !== null) {
          this.statusHeights.add(event.rx, event.status.heightMm);
        }
        break;
      case 'model_height':
        this.ghosts.add(event.rx, event.heightMm);
        break;
      case 'cmd': {
        const record: CommandRecord = {
          rx: event.rx,
          req: event.req,
          param: event.param,
          value: event.value,
          ackRx: null,
          accepted: null,
          detail: '',
        };
        const index = this.commandLog.findIndex((entry) => entry.rx > event.rx);
        if (index === -1) {
          this.commandLog.push(record);
        } else {
          this.commandLog.splice(index, 0, record);
        }
        break;
      }
      case 'ack': {
        for (let index = this.commandLog.length - 1; index >= 0; index -= 1) {
          const entry = this.commandLog[index];
          if (entry.req === event.req && entry.ackRx === null) {
            entry.ackRx = event.rx;
            entry.accepted = event.accepted;
            entry.detail = event.detail;
            break;
          }
        }
        break;
      }
      case 'other':
        break;
    }
    return { rx: event.rx, restarted };
  }

  /** Drops live samples that are too old to be shown again. */
  trim(nowMs: number): void {
    const before = nowMs - this.config.keepLiveMs;
    this.heights.dropBefore(before);
    this.statusHeights.dropBefore(before);
    this.ghosts.dropBefore(before);
    this.statuses.dropBefore(before);
    this.commandLog = this.commandLog.filter((entry) => entry.rx >= before);
  }

  clear(): void {
    this.clearSamples();
    this.counts.height = 0;
    this.counts.status = 0;
    this.counts.model_height = 0;
    this.counts.cmd = 0;
    this.counts.ack = 0;
    this.counts.other = 0;
    this.counts.unusable = 0;
    this.gatewayRestarts = 0;
  }

  private clearSamples(): void {
    this.heights.clear();
    this.statusHeights.clear();
    this.ghosts.clear();
    this.statuses.clear();
    this.commandLog = [];
    this.newestRx = null;
    this.oldestRx = null;
  }

  /** The picture of the rig at gateway time `t` (`null`: no time known yet). */
  viewAt(t: number | null, source: SourceKind): RigView {
    if (t === null) {
      return { ...EMPTY_VIEW, source };
    }
    const config = this.config;
    const gap = config.displayDelayMs;

    const held = this.statuses.at(t);
    const status = held !== null && held.ageMs <= config.noDataAfterMs ? held.value : null;

    // The real ball: the height messages; the height in status when those are missing.
    let ball = this.heights.at(t, gap);
    if (ball === null || ball.ageMs > config.noDataAfterMs) {
      const fromStatus = this.statusHeights.at(t, gap);
      if (fromStatus !== null && (ball === null || fromStatus.ageMs < ball.ageMs)) {
        ball = fromStatus;
      }
    }
    const ballFresh = ball !== null && ball.ageMs <= config.noDataAfterMs;
    const ballMm = ballFresh && ball !== null ? ball.value : null;

    const flying = status !== null && (status.state === STATE_RUN || status.state === STATE_LAUNCH);
    const ghost = this.ghosts.at(t, gap);
    const ghostMm =
      flying && ghost !== null && ghost.ageMs <= config.ghostHideAfterMs ? ghost.value : null;

    const gameActive = status !== null && status.mode === MODE_GAME;
    return {
      source,
      timeMs: t,
      noData: status === null && ballMm === null,
      state: status?.state ?? null,
      mode: status?.mode ?? null,
      fault: status !== null && status.state === STATE_FAULT,
      faultCode: status?.fault ?? 0,
      ballMm,
      ballAgeMs: ballFresh && ball !== null ? ball.ageMs : null,
      ghostMm,
      gapMm: ghostMm !== null && ballMm !== null ? ghostMm - ballMm : null,
      targetMm: status?.targetMm ?? null,
      bottomRpm: status?.bottomRpm ?? null,
      topPower: status?.topPower ?? null,
      gameActive,
      gamePhase: gameActive ? (status?.gamePhase ?? null) : null,
      gameScore: gameActive ? (status?.gameScore ?? null) : null,
      ballLevel:
        gameActive && ballMm !== null
          ? levelOf(ballMm, config.usableMinMm, config.usableMaxMm, this.levels)
          : null,
      commands: this.commandsAt(t),
    };
  }

  /** The latest commands that had arrived by time `t`, newest first. */
  private commandsAt(t: number): CommandLine[] {
    const lines: CommandLine[] = [];
    for (let index = this.commandLog.length - 1; index >= 0; index -= 1) {
      const entry = this.commandLog[index];
      if (entry.rx > t) {
        continue;
      }
      const answered = entry.ackRx !== null && entry.ackRx <= t;
      lines.push({
        req: entry.req,
        param: entry.param,
        value: entry.value,
        ageMs: t - entry.rx,
        accepted: answered ? entry.accepted : null,
        detail: answered ? entry.detail : '',
      });
      if (lines.length === COMMANDS_SHOWN) {
        break;
      }
    }
    return lines;
  }
}

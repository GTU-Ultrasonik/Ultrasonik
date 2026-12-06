// Field names of the messages the twin reads.
//
// The twin receives the same JSON messages the modules send, forwarded by the gateway with
// its own receive time. Fixed by the project documentation (Section 2.3): the message types
// and the header fields `type`, `src`, `session` and `t`. Every other name below is
// provisional until the message contract is frozen. They are defined here and nowhere else
// in the twin, and they mirror the Python wire layer (src/ultrasonik_m4/wire.py and
// session.py), so a change of the contract touches this file only.
//
// The twin only reads messages. This file has no function that builds one.

export const KEY_TYPE = 'type';
/** Gateway receive time in ms, added by the gateway to every forwarded or logged message. */
export const KEY_RECEIVED = 'rx';

export const TYPE_HEIGHT = 'height';
export const TYPE_STATUS = 'status';
export const TYPE_MODEL_HEIGHT = 'model_height';
/**
 * Commands from the gateway and the trajectory program's answers. The twin only shows them
 * (which command came, and whether it was applied or refused); it never builds one. This is
 * the only place in the twin where the command type is named (checked by readonly.test.ts).
 */
export const TYPE_COMMAND = 'command';
export const TYPE_ACK = 'ack';

// height
const KEY_HEIGHT_RAW = 'raw';
const KEY_HEIGHT_RAW_VALID = 'raw_valid';
const KEY_HEIGHT_FILTERED = 'filtered';
const KEY_HEIGHT_VALID = 'valid';

// status
const KEY_STATE = 'state';
const KEY_MODE = 'mode';
const KEY_TARGET = 'target';
const KEY_HEIGHT_USED = 'height';
const KEY_BOTTOM_RPM = 'bottom_rpm';
const KEY_BOTTOM_POWER = 'bottom_power';
const KEY_TOP_POWER = 'top_power';
const KEY_GAME_PHASE = 'game_phase';
const KEY_GAME_SCORE = 'game_score';
// Zone game (contract 1.1.0): target zone (0 = lowest) and whether the ball is in it. Not yet
// in the contract's status message; read when present.
const KEY_GAME_ZONE = 'game_zone';
const KEY_GAME_IN_ZONE = 'game_in_zone';
const KEY_FAULT = 'fault';

// model_height
const KEY_MODEL_HEIGHT = 'height';

// command and ack
const KEY_PARAM = 'param';
const KEY_VALUE = 'value';
const KEY_REQUEST = 'req';
const KEY_RESULT = 'result';
const KEY_APPLIED = 'applied';
const KEY_REASON = 'reason';
const RESULT_OK = 'ok';

export const STATE_IDLE = 'idle';
export const STATE_LAUNCH = 'launch';
export const STATE_RUN = 'run';
export const STATE_FAULT = 'fault';
export const MODE_GAME = 'game';
export const GAME_COUNTDOWN = 'countdown';
export const GAME_PLAYING = 'playing';
export const GAME_OVER = 'over';

/** What the control board reports about the rig at one moment. */
export interface StatusSample {
  state: string;
  mode: string;
  targetMm: number | null;
  heightMm: number | null;
  bottomRpm: number;
  bottomPower: number;
  topPower: number;
  gamePhase: string | null;
  gameScore: number | null;
  gameZone: number | null;
  gameInZone: boolean | null;
  fault: number;
}

export type TwinEvent =
  | { kind: 'height'; rx: number; heightMm: number | null }
  | { kind: 'status'; rx: number; status: StatusSample }
  | { kind: 'model_height'; rx: number; heightMm: number }
  | { kind: 'cmd'; rx: number; req: number; param: string; value: string }
  | { kind: 'ack'; rx: number; req: number; accepted: boolean; detail: string }
  | { kind: 'other'; rx: number; type: string };

function isNumber(value: unknown): value is number {
  return typeof value === 'number' && Number.isFinite(value);
}

function numberOrNull(value: unknown): number | null {
  return isNumber(value) ? value : null;
}

/**
 * Turns one forwarded message into what the twin needs from it.
 * Returns `null` for anything that is not a usable message; the caller counts those.
 */
export function parseMessage(message: unknown): TwinEvent | null {
  if (message === null || typeof message !== 'object' || Array.isArray(message)) {
    return null;
  }
  const fields = message as Record<string, unknown>;
  const type = fields[KEY_TYPE];
  const rx = fields[KEY_RECEIVED];
  if (typeof type !== 'string' || type === '' || !isNumber(rx)) {
    return null;
  }

  if (type === TYPE_HEIGHT) {
    const filtered = fields[KEY_HEIGHT_FILTERED];
    const raw = fields[KEY_HEIGHT_RAW];
    if (fields[KEY_HEIGHT_VALID] === true && isNumber(filtered)) {
      return { kind: 'height', rx, heightMm: filtered };
    }
    if (fields[KEY_HEIGHT_RAW_VALID] === true && isNumber(raw)) {
      return { kind: 'height', rx, heightMm: raw };
    }
    return { kind: 'height', rx, heightMm: null };
  }

  if (type === TYPE_STATUS) {
    const state = fields[KEY_STATE];
    const mode = fields[KEY_MODE];
    const bottomRpm = fields[KEY_BOTTOM_RPM];
    if (typeof state !== 'string' || typeof mode !== 'string' || !isNumber(bottomRpm)) {
      return null;
    }
    const gamePhase = fields[KEY_GAME_PHASE];
    const fault = fields[KEY_FAULT];
    return {
      kind: 'status',
      rx,
      status: {
        state,
        mode,
        targetMm: numberOrNull(fields[KEY_TARGET]),
        heightMm: numberOrNull(fields[KEY_HEIGHT_USED]),
        bottomRpm,
        bottomPower: numberOrNull(fields[KEY_BOTTOM_POWER]) ?? 0,
        topPower: numberOrNull(fields[KEY_TOP_POWER]) ?? 0,
        gamePhase: typeof gamePhase === 'string' ? gamePhase : null,
        gameScore: numberOrNull(fields[KEY_GAME_SCORE]),
        gameZone: numberOrNull(fields[KEY_GAME_ZONE]),
        gameInZone: typeof fields[KEY_GAME_IN_ZONE] === 'boolean' ? (fields[KEY_GAME_IN_ZONE] as boolean) : null,
        fault: isNumber(fault) ? fault : 0,
      },
    };
  }

  if (type === TYPE_MODEL_HEIGHT) {
    const height = fields[KEY_MODEL_HEIGHT];
    return isNumber(height) ? { kind: 'model_height', rx, heightMm: height } : null;
  }

  if (type === TYPE_COMMAND) {
    const req = fields[KEY_REQUEST];
    const param = fields[KEY_PARAM];
    if (!isNumber(req) || typeof param !== 'string') {
      return null;
    }
    return { kind: 'cmd', rx, req, param, value: shown(fields[KEY_VALUE]) };
  }

  if (type === TYPE_ACK) {
    const req = fields[KEY_REQUEST];
    if (!isNumber(req)) {
      return null;
    }
    const accepted = fields[KEY_RESULT] === RESULT_OK;
    const detail = accepted ? shown(fields[KEY_APPLIED]) : shown(fields[KEY_REASON]);
    return { kind: 'ack', rx, req, accepted, detail };
  }

  return { kind: 'other', rx, type };
}

/** A field value as text for the labels. */
function shown(value: unknown): string {
  if (typeof value === 'string') {
    return value;
  }
  if (isNumber(value)) {
    return String(Math.round(value * 1000) / 1000);
  }
  return '';
}

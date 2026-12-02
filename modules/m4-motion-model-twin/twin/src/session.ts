// Reads a session file: the gateway's log, one JSON message per line, each with the
// time the gateway received it.

import { KEY_RECEIVED, KEY_TYPE } from './wire';

export interface ParsedSession {
  /** The messages of the file, in the order of their receive times. */
  messages: Array<Record<string, unknown>>;
  /** Lines that were not a message with a receive time. */
  skipped: number;
}

export class SessionError extends Error {}

export function parseSession(text: string): ParsedSession {
  const messages: Array<Record<string, unknown>> = [];
  let skipped = 0;
  for (const line of text.split('\n')) {
    const trimmed = line.trim();
    if (trimmed === '') {
      continue;
    }
    let parsed: unknown;
    try {
      parsed = JSON.parse(trimmed);
    } catch {
      skipped += 1;
      continue;
    }
    if (parsed === null || typeof parsed !== 'object' || Array.isArray(parsed)) {
      skipped += 1;
      continue;
    }
    const record = parsed as Record<string, unknown>;
    const received = record[KEY_RECEIVED];
    if (
      typeof record[KEY_TYPE] !== 'string' ||
      typeof received !== 'number' ||
      !Number.isFinite(received)
    ) {
      skipped += 1;
      continue;
    }
    messages.push(record);
  }
  if (messages.length === 0) {
    throw new SessionError('this file is not a session file: it has no message with a receive time');
  }
  messages.sort((a, b) => (a[KEY_RECEIVED] as number) - (b[KEY_RECEIVED] as number));
  return { messages, skipped };
}

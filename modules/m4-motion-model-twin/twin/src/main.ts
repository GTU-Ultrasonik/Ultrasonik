// The stand-alone twin page: opens a session file, or listens to a gateway.
//
//   index.html                              choose a session file, or drop one on the page
//   index.html?session=sample_session.jsonl loads a session file from the same server
//   index.html?ws=ws://HOST:PORT/PATH       live data from a gateway (listen-only)
//
// Extra options for a session: &t=SECONDS (start position), &speed=NUMBER, &paused=1.
// On a slow computer &antialias=0 makes drawing cheaper and &fps=30 draws at most 30
// pictures a second, which leaves time for the incoming messages.

import { DEFAULT_CONFIG } from './config';
import { mountTwin, SessionError, type TwinHandle } from './index';
import { connectLive, type LiveCounters } from './live';

declare global {
  interface Window {
    /** The twin of this page, for inspection from the browser console and the browser tests. */
    twin?: TwinHandle;
    twinLive?: LiveCounters;
  }
}

function element<T extends HTMLElement>(id: string): T {
  const found = document.getElementById(id);
  if (found === null) {
    throw new Error(`the page has no element '${id}'`);
  }
  return found as T;
}

const panel = element<HTMLElement>('twin');
const note = element<HTMLParagraphElement>('note');
const player = element<HTMLDivElement>('player');
const playButton = element<HTMLButtonElement>('play');
const scrub = element<HTMLInputElement>('scrub');
const time = element<HTMLOutputElement>('time');
const speed = element<HTMLSelectElement>('speed');
const fileInput = element<HTMLInputElement>('session-file');
const sampleButton = element<HTMLButtonElement>('sample');

const query = new URLSearchParams(window.location.search);

const frameRate = Number(query.get('fps'));
const twin = mountTwin(panel, {
  antialias: query.get('antialias') !== '0',
  config: { maxFrameRate: Number.isFinite(frameRate) && frameRate > 0 ? frameRate : 0 },
  onError: (error) => say(`The 3D view stopped: ${error.message}`, true),
});
window.twin = twin;

function say(text: string, bad = false): void {
  note.textContent = text;
  if (bad) {
    note.setAttribute('data-tone', 'bad');
  } else {
    note.removeAttribute('data-tone');
  }
}

function seconds(ms: number): string {
  return `${(ms / 1000).toFixed(1)} s`;
}

function openSession(text: string, name: string): void {
  if (!twin.running) {
    say('The 3D view is not available, so the session cannot be shown.', true);
    return;
  }
  try {
    const summary = twin.loadSession(text);
    player.hidden = false;
    const skipped = summary.skippedLines > 0 ? `, ${summary.skippedLines} lines skipped` : '';
    say(`${name}: ${summary.messages} messages, ${seconds(summary.durationMs)}${skipped}`);
  } catch (error) {
    if (error instanceof SessionError) {
      say(`${name}: ${error.message}`, true);
    } else {
      say(`${name} could not be opened.`, true);
    }
  }
}

async function openSessionFrom(address: string): Promise<void> {
  say(`Loading ${address} ...`);
  try {
    const response = await fetch(address);
    if (!response.ok) {
      say(`${address} could not be loaded (${response.status}).`, true);
      return;
    }
    openSession(await response.text(), address);
  } catch {
    say(`${address} could not be loaded.`, true);
  }
}

fileInput.addEventListener('change', () => {
  const file = fileInput.files?.[0];
  if (file) {
    void file.text().then((text) => openSession(text, file.name));
  }
  fileInput.value = '';
});

sampleButton.addEventListener('click', () => {
  void openSessionFrom('sample_session.jsonl');
});

document.addEventListener('dragover', (event) => {
  event.preventDefault();
  document.body.classList.add('dropping');
});
document.addEventListener('dragleave', () => document.body.classList.remove('dropping'));
document.addEventListener('drop', (event) => {
  event.preventDefault();
  document.body.classList.remove('dropping');
  const file = event.dataTransfer?.files[0];
  if (file) {
    void file.text().then((text) => openSession(text, file.name));
  }
});

playButton.addEventListener('click', () => {
  const position = twin.position();
  if (position === null) {
    return;
  }
  if (position.playing) {
    twin.pause();
  } else {
    twin.play();
  }
});

let scrubbing = false;
scrub.addEventListener('input', () => {
  const position = twin.position();
  if (position !== null) {
    scrubbing = true;
    twin.seek((Number(scrub.value) / 1000) * position.durationMs);
  }
});
scrub.addEventListener('change', () => {
  scrubbing = false;
});
speed.addEventListener('change', () => twin.setSpeed(Number(speed.value)));

// Keeps the player controls in step with the session.
window.setInterval(() => {
  const position = twin.position();
  if (position === null) {
    return;
  }
  playButton.textContent = position.playing ? 'Pause' : 'Play';
  time.textContent = `${seconds(position.positionMs)} / ${seconds(position.durationMs)}`;
  if (!scrubbing && position.durationMs > 0) {
    scrub.value = String(Math.round((position.positionMs / position.durationMs) * 1000));
  }
}, 100);

// --- Start from the address of the page -----------------------------------------------------

const liveAddress = query.get('ws');
const sessionAddress = query.get('session');

if (liveAddress !== null) {
  const counters: LiveCounters = { connections: 0, messages: 0, unreadable: 0 };
  window.twinLive = counters;
  say(`Live data from ${liveAddress}`);
  connectLive(
    liveAddress,
    (message) => twin.push(message),
    (link) => twin.setLink(link),
    DEFAULT_CONFIG,
    undefined,
    counters,
  );
} else if (sessionAddress !== null) {
  void openSessionFrom(sessionAddress).then(() => {
    const start = Number(query.get('t'));
    if (query.has('t') && Number.isFinite(start)) {
      twin.seek(start * 1000);
    }
    const wantedSpeed = Number(query.get('speed'));
    if (query.has('speed') && Number.isFinite(wantedSpeed) && wantedSpeed > 0) {
      twin.setSpeed(wantedSpeed);
      speed.value = String(wantedSpeed);
    }
    if (query.get('paused') === '1') {
      twin.pause();
    }
  });
}

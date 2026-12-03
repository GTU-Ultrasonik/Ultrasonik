// Test fixture: a small page that plays the dashboard. It mounts the twin in a panel,
// hands it live messages through push() and can make the 3D view fail on purpose.

import { mountTwin, type TwinHandle } from '../../src/index';

declare global {
  interface Window {
    host?: { twin: TwinHandle; errors: string[]; pushed: number };
  }
}

const panel = document.getElementById('panel') as HTMLDivElement;
const countButton = document.getElementById('count') as HTMLButtonElement;
const breakButton = document.getElementById('break') as HTMLButtonElement;

let clicks = 0;
countButton.addEventListener('click', () => {
  clicks += 1;
  countButton.textContent = `Clicked ${clicks} times`;
});

let broken = false;
breakButton.addEventListener('click', () => {
  broken = true;
});

const errors: string[] = [];
const twin = mountTwin(panel, {
  onFrame: () => {
    if (broken) {
      throw new Error('simulated failure of the 3D view');
    }
  },
  onError: (error) => errors.push(error.message),
});

const host = { twin, errors, pushed: 0 };
window.host = host;

// The host owns the data connection; here a timer plays it.
window.setInterval(() => {
  const rx = performance.now() + 1_000_000;
  const height = 500 + 150 * Math.sin(rx / 800);
  twin.push({ type: 'height', rx, raw: height, raw_valid: true, filtered: height, valid: true });
  twin.push({
    type: 'status',
    rx,
    state: 'run',
    mode: 'sine',
    target: 500,
    height,
    bottom_rpm: 2840,
    bottom_power: 660,
    top_power: 0,
    fault: 0,
  });
  host.pushed += 2;
}, 16);

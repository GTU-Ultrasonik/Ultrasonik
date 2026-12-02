// Labels drawn over the 3D view: where the data comes from, the state of the rig and the
// measured numbers. Heights are shown in centimetres and power in percent, as everywhere
// in the interface; the gap between the two balls is shown in millimetres.

import type { RigView } from './store';

export type LinkState = 'none' | 'connecting' | 'open' | 'closed';

const STYLE_ID = 'twin-style';
const STYLE = `
.twin-root { position: relative; width: 100%; height: 100%; min-height: 240px; overflow: hidden;
  background: #101317; color: #e8ecf1; font: 13px/1.35 system-ui, "Segoe UI", sans-serif; }
.twin-root canvas { display: block; width: 100%; height: 100%; }
.twin-hud { position: absolute; left: 12px; top: 12px; max-width: 260px; pointer-events: none; }
.twin-chips { display: flex; flex-wrap: wrap; gap: 6px; margin-bottom: 8px; }
.twin-chip { padding: 2px 8px; border-radius: 10px; background: #2a313a; font-weight: 600;
  letter-spacing: 0.04em; font-size: 11px; text-transform: uppercase; }
.twin-chip[data-tone="live"] { background: #1f6f43; }
.twin-chip[data-tone="replay"] { background: #6a4bb5; }
.twin-chip[data-tone="warn"] { background: #8a5a00; }
.twin-chip[data-tone="bad"] { background: #a32828; }
.twin-values { margin: 0; padding: 8px 10px; border-radius: 8px; background: rgba(16, 19, 23, 0.72);
  display: grid; grid-template-columns: auto auto; gap: 2px 12px; }
.twin-values dt { color: #9aa5b1; }
.twin-values dd { margin: 0; text-align: right; font-variant-numeric: tabular-nums; }
.twin-banner { position: absolute; left: 50%; top: 14px; transform: translateX(-50%);
  padding: 6px 16px; border-radius: 6px; font-weight: 700; letter-spacing: 0.05em;
  background: #a32828; color: #fff; pointer-events: none; }
.twin-banner[data-tone="warn"] { background: #8a5a00; }
.twin-banner[hidden] { display: none; }
.twin-failure { position: absolute; inset: 0; display: flex; flex-direction: column;
  align-items: center; justify-content: center; gap: 6px; padding: 16px; text-align: center;
  background: #1b1f25; color: #e8ecf1; font: 14px/1.4 system-ui, "Segoe UI", sans-serif; }
.twin-failure strong { color: #ff9c9c; }
`;

function ensureStyle(document_: Document): void {
  if (document_.getElementById(STYLE_ID) === null) {
    const style = document_.createElement('style');
    style.id = STYLE_ID;
    style.textContent = STYLE;
    document_.head.appendChild(style);
  }
}

function centimetres(mm: number | null): string {
  return mm === null ? '–' : `${(mm / 10).toFixed(1)} cm`;
}

/** Replaces the content of the container with a message; the rest of the page is untouched. */
export function showFailure(container: HTMLElement, error: unknown): void {
  ensureStyle(container.ownerDocument);
  const reason = error instanceof Error ? error.message : String(error);
  const panel = container.ownerDocument.createElement('div');
  panel.className = 'twin-failure';
  panel.setAttribute('data-twin', 'failure');
  panel.setAttribute('role', 'alert');
  const title = container.ownerDocument.createElement('strong');
  title.textContent = 'The 3D view is not available.';
  const detail = container.ownerDocument.createElement('span');
  detail.textContent = reason;
  panel.append(title, detail);
  container.classList.add('twin-root');
  container.replaceChildren(panel);
}

export class Hud {
  readonly element: HTMLDivElement;
  private readonly fields = new Map<string, HTMLElement>();
  private readonly shown = new Map<string, string>();
  private readonly banner: HTMLDivElement;

  constructor(container: HTMLElement) {
    const document_ = container.ownerDocument;
    ensureStyle(document_);
    this.element = document_.createElement('div');
    this.element.className = 'twin-hud';

    const chips = document_.createElement('div');
    chips.className = 'twin-chips';
    for (const name of ['source', 'state', 'mode']) {
      const chip = document_.createElement('span');
      chip.className = 'twin-chip';
      chip.setAttribute('data-twin', name);
      chips.appendChild(chip);
      this.fields.set(name, chip);
    }
    this.element.appendChild(chips);

    const list = document_.createElement('dl');
    list.className = 'twin-values';
    const rows: Array<[string, string]> = [
      ['ball', 'Ball height'],
      ['ghost', 'Ghost ball'],
      ['gap', 'Model gap'],
      ['target', 'Target'],
      ['bottom', 'Bottom blower'],
      ['top', 'Top blower'],
      ['game', 'Game'],
    ];
    for (const [name, label] of rows) {
      const term = document_.createElement('dt');
      term.textContent = label;
      const value = document_.createElement('dd');
      value.setAttribute('data-twin', name);
      list.append(term, value);
      this.fields.set(name, value);
    }
    this.element.appendChild(list);

    this.banner = document_.createElement('div');
    this.banner.className = 'twin-banner';
    this.banner.setAttribute('data-twin', 'banner');
    this.banner.setAttribute('role', 'status');
    this.banner.hidden = true;

    container.append(this.element, this.banner);
  }

  private set(name: string, text: string, tone = ''): void {
    const key = `${text}|${tone}`;
    if (this.shown.get(name) === key) {
      return;
    }
    this.shown.set(name, key);
    const field = this.fields.get(name);
    if (field !== undefined) {
      field.textContent = text;
      if (tone === '') {
        field.removeAttribute('data-tone');
      } else {
        field.setAttribute('data-tone', tone);
      }
    }
  }

  update(view: RigView, link: LinkState): void {
    if (view.source === 'replay') {
      this.set('source', 'Replay', 'replay');
    } else if (link === 'connecting' || link === 'closed') {
      this.set('source', 'Connecting', 'warn');
    } else {
      this.set('source', 'Live', 'live');
    }
    this.set('state', view.state ?? 'no status', view.fault ? 'bad' : '');
    this.set('mode', view.mode ?? '–');

    this.set('ball', centimetres(view.ballMm));
    this.set('ghost', centimetres(view.ghostMm));
    this.set('gap', view.gapMm === null ? '–' : `${Math.round(Math.abs(view.gapMm))} mm`);
    this.set('target', centimetres(view.targetMm));
    this.set('bottom', view.bottomRpm === null ? '–' : `${Math.round(view.bottomRpm)} rpm`);
    this.set('top', view.topPower === null ? '–' : `${Math.round(view.topPower / 10)} %`);
    if (!view.gameActive) {
      this.set('game', 'off');
    } else {
      const phase = view.gamePhase ?? 'on';
      this.set('game', view.gameScore === null ? phase : `${phase}, score ${view.gameScore}`);
    }

    let text = '';
    let tone = '';
    if (view.noData) {
      text = 'NO DATA';
      tone = 'warn';
    } else if (view.fault) {
      text = view.faultCode === 0 ? 'FAULT' : `FAULT (code ${view.faultCode})`;
      tone = 'bad';
    }
    const key = `${text}|${tone}`;
    if (this.shown.get('banner') !== key) {
      this.shown.set('banner', key);
      this.banner.textContent = text;
      this.banner.hidden = text === '';
      this.banner.setAttribute('data-tone', tone);
    }
  }

  dispose(): void {
    this.element.remove();
    this.banner.remove();
  }
}

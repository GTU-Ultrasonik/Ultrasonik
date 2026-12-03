// Labels drawn over the 3D view: where the data comes from, the state of the rig and the
// measured numbers. Heights are shown in centimetres and power in percent, as everywhere
// in the interface; the gap between the two balls is shown in millimetres.

import type { CommandLine, RigView } from './store';

export type LinkState = 'none' | 'connecting' | 'open' | 'closed';

const STYLE_ID = 'twin-style';
const STYLE = `
.twin-root { position: relative; width: 100%; height: 100%; min-height: 240px; overflow: hidden;
  background: #141c2b; color: #eef2f6; font: 16px/1.4 system-ui, "Segoe UI", sans-serif; }
.twin-root canvas { display: block; width: 100%; height: 100%; }
.twin-hud { position: absolute; left: 16px; top: 16px; max-width: 320px; pointer-events: none; }
.twin-chips { display: flex; flex-wrap: wrap; gap: 6px; margin-bottom: 8px; }
.twin-chip { padding: 4px 12px; border-radius: 12px; background: #34404f; font-weight: 700;
  letter-spacing: 0.04em; font-size: 14px; text-transform: uppercase; }
.twin-chip[data-tone="live"] { background: #1f8a50; }
.twin-chip[data-tone="replay"] { background: #7a57d1; }
.twin-chip[data-tone="warn"] { background: #8a5a00; }
.twin-chip[data-tone="bad"] { background: #c62f2f; }
.twin-values { margin: 0; padding: 12px 14px; border-radius: 10px; background: rgba(10, 15, 24, 0.8);
  border: 1px solid #2e3b4e; display: grid; grid-template-columns: auto auto; gap: 4px 16px; }
.twin-values dt { color: #a9b6c6; }
.twin-values dd { margin: 0; text-align: right; font-weight: 700; font-variant-numeric: tabular-nums; }
.twin-banner { position: absolute; left: 50%; top: 14px; transform: translateX(-50%);
  padding: 8px 22px; border-radius: 8px; font-size: 20px; font-weight: 700; letter-spacing: 0.05em;
  background: #a32828; color: #fff; pointer-events: none; }
.twin-banner[data-tone="warn"] { background: #8a5a00; }
.twin-banner[hidden] { display: none; }
.twin-commands { position: absolute; right: 16px; bottom: 16px; width: 380px; padding: 12px 14px;
  border-radius: 10px; background: rgba(10, 15, 24, 0.85); border: 1px solid #2e3b4e; pointer-events: none; }
.twin-commands[hidden] { display: none; }
.twin-commands h4 { margin: 0 0 8px; font-size: 13px; letter-spacing: 0.06em; text-transform: uppercase;
  color: #9aa5b1; font-weight: 600; }
.twin-command { display: grid; grid-template-columns: 1fr auto; gap: 0 10px; padding: 6px 8px;
  border-radius: 6px; border-left: 4px solid #4a5563; margin-top: 3px; }
.twin-command code { font: 15px/1.4 ui-monospace, "Cascadia Mono", monospace; color: #e8ecf1; }
.twin-command .twin-result { font-size: 13px; font-weight: 700; text-transform: uppercase; color: #9aa5b1; }
.twin-command .twin-detail { grid-column: 1 / -1; font-size: 13px; color: #b6c0cb; }
.twin-command[data-tone="ok"] { border-left-color: #3fae6a; }
.twin-command[data-tone="ok"] .twin-result { color: #6fd393; }
.twin-command[data-tone="bad"] { border-left-color: #e05252; }
.twin-command[data-tone="bad"] .twin-result { color: #ff8d8d; }
.twin-command[data-fresh] { background: rgba(255, 255, 255, 0.09); }
.twin-toast { position: absolute; left: 50%; bottom: 18px; transform: translateX(-50%);
  max-width: min(640px, calc(100% - 440px)); padding: 12px 22px; border-radius: 12px;
  background: #1f2a3a; border: 2px solid #4a5563; color: #fff; font-weight: 600;
  text-align: center; pointer-events: none; box-shadow: 0 6px 24px rgba(0, 0, 0, 0.45); }
.twin-toast[hidden] { display: none; }
.twin-toast code { font: 700 19px/1.3 ui-monospace, "Cascadia Mono", monospace; }
.twin-toast .twin-detail { display: block; margin-top: 4px; font-size: 14px; font-weight: 400; color: #d5dbe2; }
.twin-toast[data-tone="ok"] { border-color: #3fae6a; background: #16342a; }
.twin-toast[data-tone="bad"] { border-color: #e05252; background: #3a1a1d; }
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

/** How long a new command is shown in the middle of the view, in ms. */
const TOAST_MS = 3000;
/** How long a command row stays highlighted, in ms. */
const FRESH_MS = 2000;

function resultText(line: CommandLine): string {
  if (line.accepted === null) {
    return 'sent';
  }
  return line.accepted ? 'applied' : 'refused';
}

function toneOf(line: CommandLine): string {
  if (line.accepted === null) {
    return '';
  }
  return line.accepted ? 'ok' : 'bad';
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
  private readonly commands: HTMLDivElement;
  private readonly commandRows: HTMLDivElement;
  private readonly toast: HTMLDivElement;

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

    this.commands = document_.createElement('div');
    this.commands.className = 'twin-commands';
    this.commands.setAttribute('data-twin', 'commands');
    this.commands.hidden = true;
    const heading = document_.createElement('h4');
    heading.textContent = 'Commands';
    this.commandRows = document_.createElement('div');
    this.commands.append(heading, this.commandRows);

    this.toast = document_.createElement('div');
    this.toast.className = 'twin-toast';
    this.toast.setAttribute('data-twin', 'toast');
    this.toast.setAttribute('role', 'status');
    this.toast.hidden = true;

    container.append(this.element, this.banner, this.commands, this.toast);
  }

  private showCommands(lines: CommandLine[]): void {
    const document_ = this.element.ownerDocument;
    const key = lines
      .map((line) => `${line.req}|${resultText(line)}|${line.ageMs < FRESH_MS ? 1 : 0}`)
      .join(',');
    if (this.shown.get('commands') !== key) {
      this.shown.set('commands', key);
      this.commands.hidden = lines.length === 0;
      const rows = lines.map((line) => {
        const row = document_.createElement('div');
        row.className = 'twin-command';
        const tone = toneOf(line);
        if (tone !== '') {
          row.setAttribute('data-tone', tone);
        }
        if (line.ageMs < FRESH_MS) {
          row.setAttribute('data-fresh', '');
        }
        const what = document_.createElement('code');
        what.textContent = `${line.param} = ${line.value}`;
        const result = document_.createElement('span');
        result.className = 'twin-result';
        result.textContent = resultText(line);
        row.append(what, result);
        if (line.accepted === false && line.detail !== '') {
          const detail = document_.createElement('span');
          detail.className = 'twin-detail';
          detail.textContent = line.detail;
          row.appendChild(detail);
        }
        return row;
      });
      this.commandRows.replaceChildren(...rows);
    }

    const newest = lines.length > 0 && lines[0].ageMs < TOAST_MS ? lines[0] : null;
    const toastKey = newest === null ? '' : `${newest.req}|${resultText(newest)}`;
    if (this.shown.get('toast') !== toastKey) {
      this.shown.set('toast', toastKey);
      this.toast.hidden = newest === null;
      if (newest !== null) {
        const what = document_.createElement('code');
        const mark = newest.accepted === null ? '→' : newest.accepted ? '✓' : '✗';
        what.textContent = `${newest.param} = ${newest.value}  ${mark} ${resultText(newest)}`;
        const parts: HTMLElement[] = [what];
        if (newest.accepted === false && newest.detail !== '') {
          const detail = document_.createElement('span');
          detail.className = 'twin-detail';
          detail.textContent = newest.detail;
          parts.push(detail);
        }
        this.toast.replaceChildren(...parts);
        const tone = toneOf(newest);
        if (tone === '') {
          this.toast.removeAttribute('data-tone');
        } else {
          this.toast.setAttribute('data-tone', tone);
        }
      }
    }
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

    this.showCommands(view.commands);
  }

  dispose(): void {
    this.element.remove();
    this.banner.remove();
    this.commands.remove();
    this.toast.remove();
  }
}

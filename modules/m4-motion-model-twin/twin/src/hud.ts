// Labels drawn over the 3D view: where the data comes from, the state of the rig and the
// measured numbers. Heights are shown in centimetres and power in percent, as everywhere
// in the interface; the gap between the two balls is shown in millimetres.

import type { CommandLine, RigView } from './store';

export type LinkState = 'none' | 'connecting' | 'open' | 'closed';

const STYLE_ID = 'twin-style';
const STYLE = `
.twin-root { position: relative; width: 100%; height: 100%; min-height: 240px; overflow: hidden;
  container-type: size;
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
.twin-commands { position: absolute; right: 16px; bottom: 16px; width: 410px; padding: 12px 14px;
  border-radius: 10px; background: rgba(10, 15, 24, 0.85); border: 1px solid #2e3b4e;
  pointer-events: none; display: flex; flex-direction: column; max-height: calc(100% - 190px); }
.twin-commands[hidden] { display: none; }
.twin-commands > div { flex: 1 1 auto; min-height: 0; overflow: hidden; display: flex;
  flex-direction: column; justify-content: flex-end; }
.twin-commands h4 { margin: 0 0 8px; font-size: 13px; letter-spacing: 0.06em; text-transform: uppercase;
  color: #a9b6c6; font-weight: 600; }
.twin-line { position: relative; padding-left: 4px; }
.twin-line::before { content: ""; position: absolute; left: 76px; top: 6px; bottom: 6px; width: 2px;
  background: #3a4758; }
.twin-command { position: relative; display: grid; grid-template-columns: 64px 1fr auto; gap: 0 10px;
  align-items: baseline; padding: 5px 6px 5px 0; }
.twin-command .twin-at { font: 13px/1.4 ui-monospace, "Cascadia Mono", monospace; color: #a9b6c6;
  white-space: nowrap;
  text-align: right; }
.twin-command::before { content: ""; position: absolute; left: 68px; top: 11px; width: 10px; height: 10px;
  border-radius: 50%; background: #6b7787; box-shadow: 0 0 0 3px rgba(10, 15, 24, 0.85); }
.twin-command code { padding-left: 14px; font: 15px/1.4 ui-monospace, "Cascadia Mono", monospace;
  color: #eef2f6; }
.twin-command .twin-result { font-size: 13px; font-weight: 700; text-transform: uppercase; color: #a9b6c6; }
.twin-command .twin-detail { grid-column: 2 / -1; padding-left: 14px; font-size: 13px; color: #c3ccd7;
  display: -webkit-box; -webkit-line-clamp: 2; -webkit-box-orient: vertical; overflow: hidden; }
.twin-command[data-tone="ok"]::before { background: #3fae6a; }
.twin-command[data-tone="ok"] .twin-result { color: #6fd393; }
.twin-command[data-tone="bad"]::before { background: #e05252; }
.twin-command[data-tone="bad"] .twin-result { color: #ff8d8d; }
.twin-command[data-fresh] { background: rgba(255, 255, 255, 0.08); border-radius: 6px; }
.twin-command[data-when="upcoming"] { opacity: 0.55; }
.twin-command[data-when="upcoming"]::before { background: transparent; border: 2px dashed #8a97a8;
  width: 6px; height: 6px; }
.twin-now { position: relative; display: grid; grid-template-columns: 64px 1fr; gap: 0 10px;
  margin: 4px 0; align-items: center; }
.twin-now span { font: 700 13px/1.4 ui-monospace, "Cascadia Mono", monospace; color: #ffb054;
  text-align: right; }
.twin-now::after { content: ""; height: 2px; background: #ff8a1f; margin-left: 6px; }
.twin-gauge { position: absolute; left: 16px; bottom: 16px; width: 120px;
  height: clamp(150px, calc(100% - 380px), 420px); pointer-events: none; }
@container (max-height: 540px) { .twin-gauge { display: none; } }
@container (max-width: 760px) { .twin-commands { display: none; } }
.twin-gauge[hidden] { display: none; }
.twin-gauge-track { position: absolute; left: 44px; top: 8px; bottom: 8px; width: 22px;
  border-radius: 11px; background: rgba(214, 239, 255, 0.12); border: 1px solid #3a4758; }
.twin-gauge-band { position: absolute; left: 0; right: 0; background: rgba(214, 239, 255, 0.1); }
.twin-gauge-tick { position: absolute; left: -44px; width: 38px; text-align: right;
  font: 12px/1 ui-monospace, "Cascadia Mono", monospace; color: #8a97a8; transform: translateY(50%); }
.twin-gauge-tick::after { content: ""; position: absolute; right: -10px; top: 50%; width: 6px;
  height: 1px; background: #5b6879; }
.twin-gauge-zone { position: absolute; left: -4px; right: -4px; border-radius: 4px;
  background: rgba(0, 208, 74, 0.35); border: 2px solid #00d04a; }
.twin-gauge-zone[data-in] { background: rgba(47, 107, 255, 0.45); border-color: #2f6bff; }
.twin-gauge-zone[hidden] { display: none; }
.twin-gauge-mark { position: absolute; transform: translateY(50%); }
.twin-gauge-mark[hidden] { display: none; }
.twin-gauge-mark[data-mark="target"] { left: -6px; right: -6px; height: 3px; background: #ffffff;
  border-radius: 2px; }
.twin-gauge-mark[data-mark="ghost"] { left: 2px; width: 18px; height: 18px; border-radius: 50%;
  background: rgba(79, 179, 255, 0.6); border: 2px solid #4fb3ff; }
.twin-gauge-mark[data-mark="ball"] { left: 2px; width: 18px; height: 18px; border-radius: 50%;
  background: #ff8a1f; box-shadow: 0 0 10px #ff6a00; }
.twin-toast { position: absolute; left: 50%; top: 64px; transform: translateX(-50%);
  max-width: min(640px, calc(100% - 560px)); padding: 12px 22px; border-radius: 12px;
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

/** Heights of the gauge on the left: the tube, the part the ball may use, and the lowest and
 * highest LED strip (the zones of the zone game lie evenly between them). */
export interface GaugeRange {
  tubeMm: number;
  usableMinMm: number;
  usableMaxMm: number;
  lowestStripMm: number;
  highestStripMm: number;
}

/** Zones of the zone game: the space between the lowest and highest strip split evenly. */
const GAME_ZONES = 6;

const DEFAULT_RANGE: GaugeRange = {
  tubeMm: 1000,
  usableMinMm: 50,
  usableMaxMm: 950,
  lowestStripMm: 0,
  highestStripMm: 1000,
};

export class Hud {
  readonly element: HTMLDivElement;
  private readonly fields = new Map<string, HTMLElement>();
  private readonly shown = new Map<string, string>();
  private readonly banner: HTMLDivElement;
  private readonly commands: HTMLDivElement;
  private readonly commandRows: HTMLDivElement;
  private readonly toast: HTMLDivElement;

  private readonly gauge: HTMLDivElement;
  private gaugeZone: HTMLDivElement | null = null;
  private readonly gaugeMarks = new Map<string, HTMLDivElement>();

  constructor(container: HTMLElement, private readonly range: GaugeRange = DEFAULT_RANGE) {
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

    this.gauge = this.buildGauge(document_);

    container.append(this.element, this.banner, this.commands, this.toast, this.gauge);
  }

  /** A strip with the whole height of the tube: where the ball, ghost ball and target are. */
  private buildGauge(document_: Document): HTMLDivElement {
    const gauge = document_.createElement('div');
    gauge.className = 'twin-gauge';
    gauge.setAttribute('data-twin', 'gauge');
    const track = document_.createElement('div');
    track.className = 'twin-gauge-track';
    const share = (mm: number): string => `${(100 * mm) / this.range.tubeMm}%`;
    const band = document_.createElement('div');
    band.className = 'twin-gauge-band';
    band.style.bottom = share(this.range.usableMinMm);
    band.style.top = `${100 - (100 * this.range.usableMaxMm) / this.range.tubeMm}%`;
    track.appendChild(band);
    for (let mm = 0; mm <= this.range.tubeMm; mm += 200) {
      const tick = document_.createElement('div');
      tick.className = 'twin-gauge-tick';
      tick.style.bottom = share(mm);
      tick.textContent = `${mm / 10}`;
      track.appendChild(tick);
    }
    // Target zone of the zone game: the usable range split into six zones, as the game board.
    this.gaugeZone = document_.createElement('div');
    this.gaugeZone.className = 'twin-gauge-zone';
    this.gaugeZone.setAttribute('data-twin', 'gauge-zone');
    this.gaugeZone.hidden = true;
    track.appendChild(this.gaugeZone);
    for (const name of ['target', 'ghost', 'ball']) {
      const mark = document_.createElement('div');
      mark.className = 'twin-gauge-mark';
      mark.setAttribute('data-mark', name);
      mark.hidden = true;
      track.appendChild(mark);
      this.gaugeMarks.set(name, mark);
    }
    gauge.appendChild(track);
    return gauge;
  }

  private placeZone(view: RigView): void {
    const zone = this.gaugeZone;
    if (zone === null) {
      return;
    }
    const shown =
      view.gameActive && view.gamePhase === 'playing' && view.gameZone !== null
        ? view.gameZone
        : null;
    const key = shown === null ? '' : `${shown}|${view.gameInZone === true}`;
    if (this.shown.get('gauge-zone') === key) {
      return;
    }
    this.shown.set('gauge-zone', key);
    const zones = GAME_ZONES;
    zone.hidden = shown === null || shown < 0 || shown >= zones;
    if (!zone.hidden && shown !== null) {
      const { tubeMm, lowestStripMm, highestStripMm } = this.range;
      const step = (highestStripMm - lowestStripMm) / zones;
      zone.style.bottom = `${(100 * (lowestStripMm + shown * step)) / tubeMm}%`;
      zone.style.height = `${(100 * step) / tubeMm}%`;
      if (view.gameInZone === true) {
        zone.setAttribute('data-in', '');
      } else {
        zone.removeAttribute('data-in');
      }
    }
  }

  private placeMark(name: string, mm: number | null): void {
    const mark = this.gaugeMarks.get(name);
    if (mark === undefined) {
      return;
    }
    const key = mm === null ? '' : String(Math.round(mm));
    if (this.shown.get(`gauge-${name}`) === key) {
      return;
    }
    this.shown.set(`gauge-${name}`, key);
    mark.hidden = mm === null;
    if (mm !== null) {
      const clamped = Math.min(this.range.tubeMm, Math.max(0, mm));
      mark.style.bottom = `${(100 * clamped) / this.range.tubeMm}%`;
    }
  }

  private showCommands(lines: CommandLine[], nowS: number | null): void {
    const document_ = this.element.ownerDocument;
    const past = lines.filter((line) => !line.upcoming);
    const key =
      lines
        .map(
          (line) =>
            `${line.req}|${line.upcoming ? 'u' : resultText(line)}|${line.ageMs >= 0 && line.ageMs < FRESH_MS ? 1 : 0}`,
        )
        .join(',') + `|${nowS === null ? '' : nowS.toFixed(1)}`;
    if (this.shown.get('commands') !== key) {
      this.shown.set('commands', key);
      this.commands.hidden = lines.length === 0;
      const rows: HTMLElement[] = [];
      const nowRow = (): HTMLElement => {
        const row = document_.createElement('div');
        row.className = 'twin-now';
        row.setAttribute('data-twin', 'now');
        const label = document_.createElement('span');
        label.textContent = nowS === null ? 'now' : `${nowS.toFixed(1)}`;
        row.appendChild(label);
        return row;
      };
      let nowShown = false;
      for (const line of lines) {
        if (line.upcoming && !nowShown) {
          rows.push(nowRow());
          nowShown = true;
        }
        const row = document_.createElement('div');
        row.className = 'twin-command';
        row.setAttribute('data-when', line.upcoming ? 'upcoming' : 'past');
        const tone = line.upcoming ? '' : toneOf(line);
        if (tone !== '') {
          row.setAttribute('data-tone', tone);
        }
        if (!line.upcoming && line.ageMs < FRESH_MS) {
          row.setAttribute('data-fresh', '');
        }
        const at = document_.createElement('span');
        at.className = 'twin-at';
        at.textContent = `${line.atS.toFixed(1)} s`;
        const what = document_.createElement('code');
        what.textContent = `${line.param} = ${line.value}`;
        const result = document_.createElement('span');
        result.className = 'twin-result';
        result.textContent = line.upcoming ? 'upcoming' : resultText(line);
        row.append(at, what, result);
        if (line.accepted === false && line.detail !== '') {
          const detail = document_.createElement('span');
          detail.className = 'twin-detail';
          detail.textContent = line.detail;
          row.appendChild(detail);
        }
        rows.push(row);
      }
      if (!nowShown && lines.length > 0) {
        rows.push(nowRow());
      }
      const line = document_.createElement('div');
      line.className = 'twin-line';
      line.append(...rows);
      this.commandRows.replaceChildren(line);
    }

    const latest = past.length > 0 ? past[past.length - 1] : null;
    const newest = latest !== null && latest.ageMs < TOAST_MS ? latest : null;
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
      const parts = [view.gamePhase ?? 'on'];
      if (view.gameScore !== null) {
        parts.push(`score ${view.gameScore}`);
      }
      if (view.gameZone !== null && view.gamePhase === 'playing') {
        parts.push(`zone ${view.gameZone + 1}${view.gameInZone === true ? ' ✓' : ''}`);
      }
      this.set('game', parts.join(', '));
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

    const origin = view.commands.length > 0 ? view.commands[0] : null;
    const nowS =
      origin === null || view.timeMs === null ? null : origin.atS + origin.ageMs / 1000;
    this.showCommands(view.commands, nowS);

    this.placeZone(view);
    this.placeMark('target', view.targetMm);
    this.placeMark('ghost', view.ghostMm);
    this.placeMark('ball', view.ballMm);
  }

  dispose(): void {
    this.element.remove();
    this.banner.remove();
    this.commands.remove();
    this.toast.remove();
    this.gauge.remove();
  }
}

// Time series kept by the dashboard: one row per forwarded data batch (<= 30/s),
// x = gateway receive time in seconds. Bounded, so memory stays flat over hours.
import type { Marker, RigMsg } from "./types";

export const COLUMNS = ["target_mm", "filt_mm", "raw_mm", "model_mm", "rpm", "wanted_rpm", "error_mm"] as const;
export type Column = (typeof COLUMNS)[number];

const MAX_ROWS = 30 * 60 * 15; // 15 min at 30 rows/s
const MAX_MARKERS = 500;

function num(v: unknown): number | null {
  return typeof v === "number" && Number.isFinite(v) ? v : null;
}

export class Series {
  x: number[] = [];
  cols: Record<Column, (number | null)[]> = Object.fromEntries(COLUMNS.map((c) => [c, []])) as never;
  markers: Marker[] = [];
  private last: Partial<Record<Column, number | null>> = {};
  private lastAt: Partial<Record<string, number>> = {};

  /** Feeds the newest message of each kind; returns true when a row was added. */
  addBatch(items: { rx: number; msg: RigMsg }[]): boolean {
    if (!items.length) return false;
    let rx = 0;
    for (const { rx: t, msg } of items) {
      rx = Math.max(rx, t);
      this.lastAt[msg.type] = t;
      if (msg.type === "height") {
        this.last.filt_mm = msg.filt_valid ? num(msg.filt_mm) : null;
        this.last.raw_mm = msg.raw_valid ? num(msg.raw_mm) : null;
      } else if (msg.type === "status") {
        this.last.target_mm = num(msg.target_mm);
        this.last.rpm = num(msg.rpm);
        this.last.wanted_rpm = num(msg.n_wanted_rpm);
      } else if (msg.type === "model_height") {
        this.last.model_mm = msg.valid ? num(msg.h_mm) : null;
      }
    }
    // a value older than 0.5 s is shown as a gap, never as a flat line
    const stale = (type: string) => (this.lastAt[type] ?? -1e9) < rx - 500;
    const row: Record<Column, number | null> = {
      target_mm: stale("status") ? null : this.last.target_mm ?? null,
      filt_mm: stale("height") ? null : this.last.filt_mm ?? null,
      raw_mm: stale("height") ? null : this.last.raw_mm ?? null,
      model_mm: stale("model_height") ? null : this.last.model_mm ?? null,
      rpm: stale("status") ? null : this.last.rpm ?? null,
      wanted_rpm: stale("status") ? null : this.last.wanted_rpm ?? null,
      error_mm: null,
    };
    if (row.target_mm !== null && row.filt_mm !== null) row.error_mm = row.target_mm - row.filt_mm;
    const xs = rx / 1000;
    if (this.x.length && xs <= this.x[this.x.length - 1]) return false;
    this.x.push(xs);
    for (const c of COLUMNS) this.cols[c].push(row[c]);
    if (this.x.length > MAX_ROWS + 1000) {
      const cut = this.x.length - MAX_ROWS;
      this.x.splice(0, cut);
      for (const c of COLUMNS) this.cols[c].splice(0, cut);
    }
    return true;
  }

  addMarker(rxMs: number, label: string): void {
    this.markers.push({ x: rxMs / 1000, label });
    if (this.markers.length > MAX_MARKERS) this.markers.splice(0, this.markers.length - MAX_MARKERS);
  }

  /** Index range of rows with x in [from, to]. */
  range(from: number, to: number): [number, number] {
    let lo = 0;
    while (lo < this.x.length && this.x[lo] < from) lo++;
    let hi = this.x.length - 1;
    while (hi >= lo && this.x[hi] > to) hi--;
    return [lo, hi];
  }

  /** Mean absolute error and oscillation (half the peak-to-peak of the error), in mm. */
  stats(from: number, to: number): { mean: number | null; osc: number | null; n: number } {
    const [lo, hi] = this.range(from, to);
    let sum = 0;
    let n = 0;
    let mn = Infinity;
    let mx = -Infinity;
    for (let i = lo; i <= hi; i++) {
      const e = this.cols.error_mm[i];
      if (e === null) continue;
      sum += Math.abs(e);
      n++;
      if (e < mn) mn = e;
      if (e > mx) mx = e;
    }
    return n ? { mean: sum / n, osc: (mx - mn) / 2, n } : { mean: null, osc: null, n: 0 };
  }

  toCsv(from: number, to: number): string {
    const [lo, hi] = this.range(from, to);
    const lines = ["rx_s," + COLUMNS.join(",")];
    for (let i = lo; i <= hi; i++) {
      lines.push([this.x[i].toFixed(3), ...COLUMNS.map((c) => {
        const v = this.cols[c][i];
        return v === null ? "" : v.toFixed(1);
      })].join(","));
    }
    for (const m of this.markers) {
      if (m.x >= from && m.x <= to) lines.push(`# marker,${m.x.toFixed(3)},"${m.label.replace(/"/g, "'")}"`);
    }
    return lines.join("\n") + "\n";
  }
}

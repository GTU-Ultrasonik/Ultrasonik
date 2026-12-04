// Samples ordered by the gateway's receive time, and how the twin reads them.
//
// The twin never invents motion. A value at a moment between two samples is a straight
// line between them, but only when the two samples are close together (at most
// `maxGapMs` apart, the display delay). Across a longer gap, and after the newest
// sample, the last sample is held as it is.

/** Index of the last element of `times` that is <= t, or -1. */
export function lastAtOrBefore(times: readonly number[], t: number): number {
  let low = 0;
  let high = times.length - 1;
  let found = -1;
  while (low <= high) {
    const middle = (low + high) >> 1;
    if (times[middle] <= t) {
      found = middle;
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return found;
}

export interface Reading {
  value: number;
  /** Time since the sample the value is based on (0 when the moment has a later sample too). */
  ageMs: number;
  /** True when the value lies on the line between two samples. */
  interpolated: boolean;
}

/** Samples of one number over time (a height). */
export class NumberTimeline {
  private times: number[] = [];
  private values: number[] = [];

  get length(): number {
    return this.times.length;
  }

  get newestTime(): number | null {
    return this.times.length === 0 ? null : this.times[this.times.length - 1];
  }

  add(time: number, value: number): void {
    const count = this.times.length;
    if (count === 0 || time >= this.times[count - 1]) {
      this.times.push(time);
      this.values.push(value);
      return;
    }
    // A sample that arrived out of order is put in its place.
    const index = lastAtOrBefore(this.times, time) + 1;
    this.times.splice(index, 0, time);
    this.values.splice(index, 0, value);
  }

  /** The value at time `t`, or `null` when no sample is that old. */
  at(t: number, maxGapMs: number): Reading | null {
    const index = lastAtOrBefore(this.times, t);
    if (index < 0) {
      return null;
    }
    const before = this.times[index];
    const value = this.values[index];
    if (index + 1 < this.times.length) {
      const after = this.times[index + 1];
      const gap = after - before;
      if (gap > 0 && gap <= maxGapMs) {
        const share = (t - before) / gap;
        return {
          value: value + (this.values[index + 1] - value) * share,
          ageMs: 0,
          interpolated: true,
        };
      }
    }
    return { value, ageMs: t - before, interpolated: false };
  }

  /** Forgets samples older than `time`, but keeps the last one before it. */
  dropBefore(time: number): void {
    const index = lastAtOrBefore(this.times, time);
    if (index > 0) {
      this.times.splice(0, index);
      this.values.splice(0, index);
    }
  }

  clear(): void {
    this.times = [];
    this.values = [];
  }
}

export interface Held<T> {
  value: T;
  ageMs: number;
}

/** Samples of a whole record over time (a status). The latest one at a moment is used as it is. */
export class RecordTimeline<T> {
  private times: number[] = [];
  private values: T[] = [];

  get length(): number {
    return this.times.length;
  }

  get newestTime(): number | null {
    return this.times.length === 0 ? null : this.times[this.times.length - 1];
  }

  add(time: number, value: T): void {
    const count = this.times.length;
    if (count === 0 || time >= this.times[count - 1]) {
      this.times.push(time);
      this.values.push(value);
      return;
    }
    const index = lastAtOrBefore(this.times, time) + 1;
    this.times.splice(index, 0, time);
    this.values.splice(index, 0, value);
  }

  at(t: number): Held<T> | null {
    const index = lastAtOrBefore(this.times, t);
    return index < 0 ? null : { value: this.values[index], ageMs: t - this.times[index] };
  }

  dropBefore(time: number): void {
    const index = lastAtOrBefore(this.times, time);
    if (index > 0) {
      this.times.splice(0, index);
      this.values.splice(0, index);
    }
  }

  clear(): void {
    this.times = [];
    this.values = [];
  }
}

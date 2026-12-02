// Two clocks that answer the same question: "which gateway time is it now?"
//
// - GatewayClock (live data): the browser's clock and the gateway's clock are different
//   clocks, so they are never compared directly. For every arriving message the difference
//   (local arrival time - gateway receive time) is noted; the smallest difference seen in
//   the last seconds belongs to the message with the least delay and is the best estimate
//   of the offset between the two clocks.
// - ReplayClock (session file): a position inside the recording that advances while playing.

export interface TwinClock {
  /** Gateway time for the local time `localMs`, or `null` when it is not known yet. */
  now(localMs: number): number | null;
}

export class GatewayClock implements TwinClock {
  // Arrivals whose offset is the smallest among all later ones (a sliding-window minimum).
  private candidates: Array<{ localMs: number; offset: number }> = [];

  constructor(private readonly windowMs: number) {}

  /** Notes one arrival: gateway receive time `rx`, seen at local time `localMs`. */
  observe(rx: number, localMs: number): void {
    const offset = localMs - rx;
    while (
      this.candidates.length > 0 &&
      this.candidates[this.candidates.length - 1].offset >= offset
    ) {
      this.candidates.pop();
    }
    this.candidates.push({ localMs, offset });
    this.forget(localMs);
  }

  now(localMs: number): number | null {
    this.forget(localMs);
    if (this.candidates.length === 0) {
      return null;
    }
    return localMs - this.candidates[0].offset;
  }

  reset(): void {
    this.candidates = [];
  }

  private forget(localMs: number): void {
    // The newest arrival is always kept, so the clock keeps running when data stops.
    while (this.candidates.length > 1 && this.candidates[0].localMs < localMs - this.windowMs) {
      this.candidates.shift();
    }
  }
}

export class ReplayClock implements TwinClock {
  private positionMs = 0;
  private lastLocalMs: number | null = null;
  playing = false;
  speed = 1;
  loop = true;

  constructor(
    readonly startMs: number,
    readonly endMs: number,
  ) {}

  get durationMs(): number {
    return Math.max(0, this.endMs - this.startMs);
  }

  /** Position inside the recording in ms. */
  get position(): number {
    return this.positionMs;
  }

  seek(positionMs: number): void {
    this.positionMs = Math.min(Math.max(positionMs, 0), this.durationMs);
  }

  now(localMs: number): number {
    if (this.lastLocalMs !== null && this.playing) {
      const step = Math.max(0, localMs - this.lastLocalMs) * this.speed;
      let position = this.positionMs + step;
      if (position >= this.durationMs) {
        if (this.loop && this.durationMs > 0) {
          position %= this.durationMs;
        } else {
          position = this.durationMs;
          this.playing = false;
        }
      }
      this.positionMs = position;
    }
    this.lastLocalMs = localMs;
    return this.startMs + this.positionMs;
  }
}

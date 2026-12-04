// The rule behind "the twin never invents motion": a value between two close samples is
// the straight line between them; otherwise the last sample is held.

import { describe, expect, it } from 'vitest';

import { GatewayClock, ReplayClock } from '../../src/clock';
import { NumberTimeline, RecordTimeline, lastAtOrBefore } from '../../src/timeline';

const GAP = 100;

describe('lastAtOrBefore', () => {
  it('finds the last element that is not later than the time', () => {
    const times = [10, 20, 20, 30];
    expect(lastAtOrBefore(times, 5)).toBe(-1);
    expect(lastAtOrBefore(times, 10)).toBe(0);
    expect(lastAtOrBefore(times, 20)).toBe(2);
    expect(lastAtOrBefore(times, 29.9)).toBe(2);
    expect(lastAtOrBefore(times, 1000)).toBe(3);
    expect(lastAtOrBefore([], 1)).toBe(-1);
  });
});

describe('NumberTimeline', () => {
  it('has no value before its first sample', () => {
    const timeline = new NumberTimeline();
    expect(timeline.at(0, GAP)).toBeNull();
    timeline.add(100, 500);
    expect(timeline.at(99, GAP)).toBeNull();
  });

  it('draws a straight line between two close samples, by receive time', () => {
    const timeline = new NumberTimeline();
    timeline.add(1000, 400);
    timeline.add(1040, 420);
    expect(timeline.at(1000, GAP)).toEqual({ value: 400, ageMs: 0, interpolated: true });
    expect(timeline.at(1010, GAP)?.value).toBeCloseTo(405, 9);
    expect(timeline.at(1030, GAP)?.value).toBeCloseTo(415, 9);
  });

  it('holds the last sample after the newest one and reports its age', () => {
    const timeline = new NumberTimeline();
    timeline.add(1000, 400);
    timeline.add(1040, 420);
    expect(timeline.at(1040, GAP)).toEqual({ value: 420, ageMs: 0, interpolated: false });
    expect(timeline.at(1500, GAP)).toEqual({ value: 420, ageMs: 460, interpolated: false });
  });

  it('holds the last sample across a gap longer than the display delay', () => {
    const timeline = new NumberTimeline();
    timeline.add(1000, 400);
    timeline.add(1900, 800);
    for (const t of [1001, 1450, 1899]) {
      const reading = timeline.at(t, GAP);
      expect(reading?.value).toBe(400);
      expect(reading?.interpolated).toBe(false);
      expect(reading?.ageMs).toBe(t - 1000);
    }
    expect(timeline.at(1900, GAP)?.value).toBe(800);
  });

  it('never shows a value outside the two samples around the moment', () => {
    const timeline = new NumberTimeline();
    const samples: Array<[number, number]> = [];
    let time = 0;
    let seed = 12345;
    const random = (): number => {
      seed = (seed * 1103515245 + 12345) % 2147483648;
      return seed / 2147483648;
    };
    for (let index = 0; index < 400; index += 1) {
      time += 5 + random() * 180;
      const value = 500 + 300 * Math.sin(time / 700) + (random() - 0.5) * 20;
      samples.push([time, value]);
      timeline.add(time, value);
    }
    for (let check = 0; check < 5000; check += 1) {
      const t = samples[0][0] + random() * (time - samples[0][0]);
      const index = samples.findIndex((sample) => sample[0] > t) - 1;
      const before = samples[index];
      const after = samples[index + 1];
      const reading = timeline.at(t, GAP);
      expect(reading).not.toBeNull();
      const low = Math.min(before[1], after[1]) - 1e-9;
      const high = Math.max(before[1], after[1]) + 1e-9;
      expect(reading!.value).toBeGreaterThanOrEqual(low);
      expect(reading!.value).toBeLessThanOrEqual(high);
      if (after[0] - before[0] > GAP) {
        expect(reading!.value).toBe(before[1]);
      } else {
        const share = (t - before[0]) / (after[0] - before[0]);
        expect(reading!.value).toBeCloseTo(before[1] + (after[1] - before[1]) * share, 6);
      }
    }
  });

  it('puts a sample that arrives out of order in its place', () => {
    const timeline = new NumberTimeline();
    timeline.add(100, 1);
    timeline.add(160, 3);
    timeline.add(130, 2);
    expect(timeline.at(130, GAP)?.value).toBe(2);
    expect(timeline.at(115, GAP)?.value).toBeCloseTo(1.5, 9);
    expect(timeline.newestTime).toBe(160);
  });

  it('forgets old samples but keeps the one still needed', () => {
    const timeline = new NumberTimeline();
    for (let index = 0; index < 10; index += 1) {
      timeline.add(index * 50, index);
    }
    timeline.dropBefore(260);
    expect(timeline.length).toBe(5);
    expect(timeline.at(260, GAP)?.value).toBeCloseTo(5.2, 9);
    timeline.clear();
    expect(timeline.length).toBe(0);
    expect(timeline.newestTime).toBeNull();
  });
});

describe('RecordTimeline', () => {
  it('gives the latest record at a moment, unchanged, with its age', () => {
    const timeline = new RecordTimeline<{ state: string }>();
    expect(timeline.at(5)).toBeNull();
    timeline.add(100, { state: 'idle' });
    timeline.add(133, { state: 'run' });
    expect(timeline.at(120)).toEqual({ value: { state: 'idle' }, ageMs: 20 });
    expect(timeline.at(133)).toEqual({ value: { state: 'run' }, ageMs: 0 });
    expect(timeline.at(5000)?.ageMs).toBe(4867);
    timeline.dropBefore(200);
    expect(timeline.length).toBe(1);
  });
});

describe('GatewayClock', () => {
  it('is unknown before the first message', () => {
    expect(new GatewayClock(10000).now(50)).toBeNull();
  });

  it('uses the arrival with the smallest delay as the clock offset', () => {
    const clock = new GatewayClock(10000);
    // local = rx + 700000 (different clocks) + network delay
    clock.observe(1000, 701000 + 30);
    clock.observe(1033, 701033 + 5);
    clock.observe(1066, 701066 + 80);
    // Smallest delay seen: 5 ms. Gateway time = local - 700005.
    expect(clock.now(701200)).toBe(1195);
  });

  it('forgets small delays that are older than its window', () => {
    const clock = new GatewayClock(10000);
    clock.observe(0, 700000 + 2);
    clock.observe(5000, 705000 + 40);
    clock.observe(12000, 712000 + 25);
    // The 2 ms arrival is 12 s old; the smallest delay inside the window is 25 ms.
    expect(clock.now(712100)).toBe(12075);
  });

  it('keeps running on the last offset when data stops, and can be reset', () => {
    const clock = new GatewayClock(10000);
    clock.observe(1000, 5000);
    expect(clock.now(65000)).toBe(61000);
    clock.reset();
    expect(clock.now(65000)).toBeNull();
  });
});

describe('ReplayClock', () => {
  it('advances only while playing, at the chosen speed', () => {
    const clock = new ReplayClock(5000, 9000);
    expect(clock.durationMs).toBe(4000);
    expect(clock.now(100)).toBe(5000);
    clock.playing = true;
    expect(clock.now(100)).toBe(5000);
    expect(clock.now(600)).toBe(5500);
    clock.speed = 2;
    expect(clock.now(1100)).toBe(6500);
    clock.playing = false;
    expect(clock.now(9000)).toBe(6500);
  });

  it('starts again from the beginning at the end, or stops when looping is off', () => {
    const looping = new ReplayClock(0, 1000);
    looping.playing = true;
    looping.now(0);
    expect(looping.now(1250)).toBe(250);

    const once = new ReplayClock(0, 1000);
    once.loop = false;
    once.playing = true;
    once.now(0);
    expect(once.now(1250)).toBe(1000);
    expect(once.playing).toBe(false);
  });

  it('keeps a requested position inside the recording', () => {
    const clock = new ReplayClock(100, 600);
    clock.seek(-50);
    expect(clock.position).toBe(0);
    clock.seek(99999);
    expect(clock.position).toBe(500);
    clock.seek(250);
    expect(clock.now(0)).toBe(350);
  });
});

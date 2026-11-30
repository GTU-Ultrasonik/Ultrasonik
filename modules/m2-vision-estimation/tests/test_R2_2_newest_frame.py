"""R2.2 / T2.2: every frame processed in time, only the newest frame used.

A synthetic video is fed at 120 fps by the grabber thread; the processing loop
is slowed on purpose (3 % of the frames, 25 ms) as if the computer were busy.
Pass: 95th-percentile processing time below 10 ms; the processed frame is never
older than the newest available one (no backlog after a slow-down).

The frames are rendered before the run, so the feed really is 120 fps even on a
slow CI machine (rendering is the stand-in's work, not M2's). Frame age is
measured from the moment the grabber handed the frame over.
"""
import random
import time

import numpy as np

from helpers import cfg
from m2vision import synth
from m2vision.capture import Frame, Grabber, LatestSlot, _sleep_until
from m2vision.pipeline import VisionCore

FPS = 120.0


class PrerenderedFeed:
    """Plays pre-rendered frames at a fixed rate, cycling, with new frame numbers and times."""

    def __init__(self, images, fps: float, seconds: float):
        self.images, self.period, self.n_total = images, 1.0 / fps, int(seconds * fps)
        self.n = 0
        self.t0 = time.monotonic()

    def read(self):
        if self.n >= self.n_total:
            return None
        t = self.n * self.period
        _sleep_until(self.t0 + t)
        self.n += 1
        return Frame(self.images[self.n % len(self.images)], self.n, t)

    def close(self):
        pass


def test_R2_2_newest_frame_only_and_processing_time(record, save_series):
    images = [f.image for f in synth.frames(synth.make("wave", duration_s=0.5, fps=FPS))]
    feed = PrerenderedFeed(images, FPS, 6.0)
    slot = LatestSlot()
    core = VisionCore(cfg())
    grabber = Grabber(feed, slot)
    rng = random.Random(7)
    proc_ms, stale, age_ms, taken = [], [], [], []
    grabber.start()
    while True:
        f = slot.take(timeout=1.0)
        if f is None:
            break
        stale.append(slot.newest_no() - f.frame_no)          # newer frames that already existed
        age_ms.append((time.monotonic() - f.arrived_s) * 1000.0)
        t0 = time.perf_counter()
        core.process(f)
        proc_ms.append((time.perf_counter() - t0) * 1000.0)
        taken.append(f.frame_no)
        if rng.random() < 0.03:
            time.sleep(0.025)                                 # slowed on purpose
    grabber.join(2.0)
    feed_fps = (feed.n - 1) / (time.monotonic() - feed.t0)
    proc_ms, stale, age_ms = np.array(proc_ms), np.array(stale), np.array(age_ms)
    save_series("R2_2_newest_frame", proc_ms=proc_ms, age_ms=age_ms, taken=np.array(taken))
    p95 = float(np.percentile(proc_ms, 95))
    stale_share = float(np.mean(stale > 0) * 100)
    record("R2.2", "feed rate (pre-rendered synthetic video)", feed_fps, 115.0, ">=", "fps", note="test setup")
    ok1 = record("R2.2", "95th-percentile processing time, 120 fps", p95, 10.0, "<", "ms")
    # a frame can arrive in the microseconds between take() and the check: allow that race only
    ok2 = record("R2.2", "frames taken while a newer one existed", stale_share, 1.0, "<=", "%")
    ok3 = record("R2.2", "95th-percentile wait from arrival to processing (one period = 8.3 ms)",
                 float(np.percentile(age_ms, 95)), 8.33, "<=", "ms")
    record("R2.2", "frames skipped instead of queued", slot.skipped, 1, ">=", "frames",
           note="slow-downs skip frames; nothing is queued")
    assert ok1 and ok2 and ok3, (p95, stale_share, np.percentile(age_ms, 95))
    assert slot.skipped >= 1
    assert all(b > a for a, b in zip(taken, taken[1:]))       # never an older frame after a newer one

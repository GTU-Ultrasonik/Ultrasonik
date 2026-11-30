"""R2.2 / T2.2: every frame processed in time, only the newest frame used.

A synthetic video is fed at 120 fps by the grabber thread; the processing loop
is slowed on purpose (3 % of the frames, 25 ms) as if the computer were busy.
Pass: 95th-percentile processing time below 10 ms; the processed frame is never
older than the newest available one (no backlog after a slow-down).
"""
import random
import time

import numpy as np

from helpers import cfg
from m2vision import synth
from m2vision.capture import Grabber, LatestSlot, SyntheticSource
from m2vision.pipeline import VisionCore


def test_R2_2_newest_frame_only_and_processing_time(record, save_series):
    sc = synth.make("wave", duration_s=6.0, fps=120.0)
    src = SyntheticSource(sc, realtime=True)
    slot = LatestSlot()
    core = VisionCore(cfg())
    grabber = Grabber(src, slot)
    rng = random.Random(7)
    proc_ms, stale, age_ms, taken = [], [], [], []
    grabber.start()
    while True:
        f = slot.take(timeout=1.0)
        if f is None:
            break
        stale.append(slot.newest_no() - f.frame_no)          # newer frames that already existed
        age_ms.append((time.monotonic() - src.t0 - f.t_s) * 1000.0)
        t0 = time.perf_counter()
        core.process(f)
        proc_ms.append((time.perf_counter() - t0) * 1000.0)
        taken.append(f.frame_no)
        if rng.random() < 0.03:
            time.sleep(0.025)                                 # slowed on purpose
    grabber.join(2.0)
    proc_ms, stale, age_ms = np.array(proc_ms), np.array(stale), np.array(age_ms)
    save_series("R2_2_newest_frame", proc_ms=proc_ms, age_ms=age_ms, taken=np.array(taken))
    p95 = float(np.percentile(proc_ms, 95))
    stale_share = float(np.mean(stale > 0) * 100)
    ok1 = record("R2.2", "95th-percentile processing time, 120 fps", p95, 10.0, "<", "ms")
    # a frame can arrive in the microseconds between take() and the check: allow that race only
    ok2 = record("R2.2", "frames taken while a newer one existed", stale_share, 1.0, "<=", "%")
    ok3 = record("R2.2", "95th-percentile frame age when taken (one period = 8.3 ms)",
                 float(np.percentile(age_ms, 95)), 8.33 + 2.0, "<=", "ms")
    record("R2.2", "frames skipped instead of queued", slot.skipped, 1, ">=", "frames",
           note="slow-downs skip frames; nothing is queued")
    assert ok1 and ok2 and ok3, (p95, stale_share, np.percentile(age_ms, 95))
    assert slot.skipped >= 1
    assert all(b > a for a, b in zip(taken, taken[1:]))       # never an older frame after a newer one

"""Run the M2 processing frame by frame on a synthetic video (no threads, synthetic clock)."""
from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import numpy as np

from m2vision import config, synth
from m2vision.capture import Frame
from m2vision.pipeline import VisionCore


@dataclass
class Run:
    t: np.ndarray
    truth: np.ndarray          # height at the capture time (what the output should be)
    seen: np.ndarray           # height shown in the image
    raw: np.ndarray            # NaN where raw invalid
    filt: np.ndarray           # NaN where filtered invalid
    vel: np.ndarray
    raw_valid: np.ndarray
    filt_valid: np.ndarray
    bridged: np.ndarray
    has_ball: np.ndarray
    reasons: list
    proc_ms: np.ndarray
    core: VisionCore

    def after(self, t0: float) -> np.ndarray:
        return self.t >= t0


def cfg(**over) -> dict:
    return config.load_config(overrides=over or None)


def run(sc: synth.Scenario, settings: dict | None = None,
        raw_hook: Callable[[int, float], float] | None = None,
        core: VisionCore | None = None) -> Run:
    core = core or VisionCore(settings or cfg())
    core.raw_hook = raw_hook
    rows = []
    for f in synth.frames(sc):
        m = core.measure(Frame(f.image, f.frame_no, f.t_s, f.truth_mm, f.seen_mm))
        msg = core.estimate(m)
        rows.append((f.t_s, f.truth_mm, f.seen_mm, msg.raw_mm if msg.raw_valid else np.nan,
                     msg.filt_mm if msg.filt_valid else np.nan, msg.vel_mm_s if msg.filt_valid else np.nan,
                     msg.raw_valid, msg.filt_valid, msg.bridged, f.has_ball, m.reason, m.proc_ms))
    cols = list(zip(*rows))
    arr = [np.array(c, dtype=float) for c in cols[:6]] + [np.array(c, dtype=bool) for c in cols[6:10]]
    return Run(*arr, list(cols[10]), np.array(cols[11], dtype=float), core)


def rms(x: np.ndarray) -> float:
    x = x[np.isfinite(x)]
    return float(np.sqrt(np.mean(x ** 2))) if x.size else float("nan")

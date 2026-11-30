"""Plausibility checks, frame rate and the height estimator (Section 5.3).

Plausibility: a reading outside the tube, or a jump the ball cannot make between
two frames (more than 60 mm per frame), is rejected. If the ball really is
somewhere else (for example after a wrong first reading), a few consistent
readings in a row are accepted as the new position.

Frame rate: averaged over the last second of capture times; below 55 fps all
data is invalid (also before enough frames have been seen).

Estimator: a two-state Kalman filter (height, velocity) on the real capture
times. Readings too far from the prediction are rejected (gate); gaps of up to
5 frames and 80 ms are bridged by prediction and flagged; after a longer gap the
filtered output is invalid and the filter restarts. The result is moved forward
by the camera delay (output = height at the capture time, not at the exposure).

Filter strength 0..1 trades smoothing against speed. One fixed-gain filter
cannot give both: heavy smoothing on a still ball (R2.5) lags a 0.5 Hz wave
(R2.4). So the same two-state filter runs twice on the same readings, an agile
one (strength 0) and one with the chosen strength, and the output moves from the
smooth to the agile estimate when the two disagree by more than the noise could
explain (a few mm): smooth when the ball holds, fast when it moves. With
strength 0 both are the same filter.
"""
from __future__ import annotations

import math
from collections import deque
from dataclasses import dataclass

import numpy as np


# ---------------------------------------------------------------- plausibility

class Plausibility:
    def __init__(self, tube_min_mm: float, tube_max_mm: float, jump_limit_mm: float = 60.0,
                 reacquire_frames: int = 3):
        self.lo, self.hi = tube_min_mm, tube_max_mm
        self.jump = jump_limit_mm
        self.reacquire = reacquire_frames
        self.reset()

    def reset(self) -> None:
        self.last_mm: float | None = None
        self.last_frame = 0
        self.pending: list[tuple[int, float]] = []

    def check(self, frame_no: int, h_mm: float) -> tuple[bool, str]:
        if not (self.lo <= h_mm <= self.hi) or not math.isfinite(h_mm):
            return False, "outside tube"
        if self.last_mm is None:
            self.last_mm, self.last_frame = h_mm, frame_no
            return True, ""
        n = max(1, frame_no - self.last_frame)
        if abs(h_mm - self.last_mm) <= self.jump * n:
            self.last_mm, self.last_frame = h_mm, frame_no
            self.pending.clear()
            return True, ""
        # rejected; a run of consistent readings elsewhere means the ball really is there
        if self.pending and abs(h_mm - self.pending[-1][1]) <= self.jump * max(1, frame_no - self.pending[-1][0]) \
                and frame_no - self.pending[-1][0] == 1:
            self.pending.append((frame_no, h_mm))
        else:
            self.pending = [(frame_no, h_mm)]
        if len(self.pending) >= self.reacquire:
            self.last_mm, self.last_frame = h_mm, frame_no
            self.pending.clear()
            return True, "reacquired"
        return False, "jump"


class FpsMeter:
    """Frame rate from the capture times of the last `window_s` seconds."""

    def __init__(self, window_s: float = 1.0, min_span_s: float = 0.25):
        self.window = window_s
        self.min_span = min_span_s
        self.times: deque[float] = deque()

    def update(self, t_s: float) -> float:
        self.times.append(t_s)
        while self.times and t_s - self.times[0] > self.window:
            self.times.popleft()
        return self.fps()

    def fps(self) -> float:
        if len(self.times) < 2:
            return 0.0
        span = self.times[-1] - self.times[0]
        if span < self.min_span:
            return 0.0
        return (len(self.times) - 1) / span


# ---------------------------------------------------------------- Kalman

class Kalman2:
    """Constant-velocity Kalman filter, state [h mm, v mm/s], white-acceleration process noise."""

    def __init__(self, accel_sigma: float, meas_sigma: float):
        self.qa = accel_sigma ** 2
        self.r = meas_sigma ** 2
        self.x = np.zeros(2)
        self.P = np.eye(2)
        self.t: float | None = None

    def init(self, t: float, h: float) -> None:
        self.x = np.array([h, 0.0])
        self.P = np.diag([self.r, 1e6])
        self.t = t

    def predict(self, t: float) -> None:
        dt = t - self.t
        if dt <= 0:
            return
        F = np.array([[1.0, dt], [0.0, 1.0]])
        Q = self.qa * np.array([[dt ** 4 / 4, dt ** 3 / 2], [dt ** 3 / 2, dt ** 2]])
        self.x = F @ self.x
        self.P = F @ self.P @ F.T + Q
        self.t = t

    def innovation(self, h: float) -> tuple[float, float]:
        return h - self.x[0], self.P[0, 0] + self.r

    def update(self, h: float) -> None:
        y, S = self.innovation(h)
        K = self.P[:, 0] / S
        self.x = self.x + K * y
        self.P = self.P - np.outer(K, self.P[0, :])


@dataclass
class Estimate:
    h_mm: float = float("nan")
    v_mm_s: float = float("nan")
    valid: bool = False
    bridged: bool = False
    gated: bool = False


class HeightEstimator:
    def __init__(self, filter_strength: float = 0.8, accel_agile_mm_s2: float = 3000.0,
                 accel_smooth_min_mm_s2: float = 30.0, meas_sigma_mm: float = 1.0,
                 blend_start_mm: float = 1.0, blend_width_mm: float = 2.0, gate_sigma: float = 6.0,
                 gate_min_mm: float = 20.0, bridge_max_frames: int = 5, bridge_max_s: float = 0.080,
                 warmup_frames: int = 3, camera_delay_ms: float = 0.0):
        self.a_agile = accel_agile_mm_s2
        self.a_min = accel_smooth_min_mm_s2
        self.meas_sigma = meas_sigma_mm
        self.blend_start = blend_start_mm
        self.blend_width = blend_width_mm
        self.gate_sigma = gate_sigma
        self.gate_min = gate_min_mm
        self.bridge_frames = bridge_max_frames
        self.bridge_s = bridge_max_s
        self.warmup = warmup_frames
        self.delay_s = camera_delay_ms / 1000.0
        self.strength = 0.0
        self.set_strength(filter_strength)
        self.restarts = 0
        self.reset()

    @classmethod
    def from_config(cls, est: dict) -> "HeightEstimator":
        return cls(**{k: est[k] for k in (
            "filter_strength", "accel_agile_mm_s2", "accel_smooth_min_mm_s2", "meas_sigma_mm", "blend_start_mm",
            "blend_width_mm", "gate_sigma", "gate_min_mm", "bridge_max_frames", "bridge_max_s", "warmup_frames",
            "camera_delay_ms")})

    def set_strength(self, s: float) -> None:
        """0 = no extra smoothing (agile filter only), 1 = smoothest. Takes effect at once."""
        self.strength = min(1.0, max(0.0, float(s)))
        a_smooth = self.a_agile * (self.a_min / self.a_agile) ** self.strength
        if hasattr(self, "smooth"):
            self.smooth.qa = a_smooth ** 2
        self._a_smooth = a_smooth

    def reset(self) -> None:
        self.agile = Kalman2(self.a_agile, self.meas_sigma)
        self.smooth = Kalman2(self._a_smooth, self.meas_sigma)
        self.started = False
        self.n_meas = 0
        self.last_real_t = 0.0
        self.last_real_frame = 0

    def _restart(self) -> None:
        if self.started:
            self.restarts += 1
        self.reset()

    def _output(self, bridged: bool, gated: bool = False) -> Estimate:
        ha, va = self.agile.x
        hs, vs = self.smooth.x
        w = min(1.0, max(0.0, (abs(hs - ha) - self.blend_start) / self.blend_width)) if self.blend_width > 0 else 1.0
        h = (1 - w) * hs + w * ha
        v = (1 - w) * vs + w * va
        # move forward by the camera delay: the height now, not at the exposure
        return Estimate(h + v * self.delay_s, v, self.n_meas >= self.warmup, bridged, gated)

    def step(self, frame_no: int, t_capture_s: float, h_mm: float | None) -> Estimate:
        """One frame: `h_mm` is the plausible raw height, or None (no usable reading)."""
        t = t_capture_s - self.delay_s          # the moment the frame shows
        if self.started:
            gap_frames = frame_no - self.last_real_frame
            gap_s = t - self.last_real_t
            long_gap = gap_frames - 1 > self.bridge_frames or gap_s > self.bridge_s + 0.02
            if long_gap:
                self._restart()                  # also after frames the camera never delivered
        if not self.started:
            if h_mm is None:
                return Estimate()
            self.agile.init(t, h_mm)
            self.smooth.init(t, h_mm)
            self.started, self.n_meas = True, 1
            self.last_real_t, self.last_real_frame = t, frame_no
            return self._output(False)

        self.agile.predict(t)
        self.smooth.predict(t)
        gated = False
        if h_mm is not None:
            y, S = self.agile.innovation(h_mm)
            if abs(y) > max(self.gate_min, self.gate_sigma * math.sqrt(S)):
                gated = True
                h_mm = None
        if h_mm is not None:
            self.agile.update(h_mm)
            self.smooth.update(h_mm)
            self.n_meas += 1
            self.last_real_t, self.last_real_frame = t, frame_no
            return self._output(False)

        # no reading: bridge by prediction while the gap is short
        gap_frames = frame_no - self.last_real_frame
        gap_s = t - self.last_real_t
        if gap_frames <= self.bridge_frames and gap_s <= self.bridge_s and self.n_meas >= self.warmup:
            return self._output(True, gated)
        self._restart()
        return Estimate(gated=gated)

"""A simulated ball in the tube for the ball plan of the characterization tool (S level only).

It plays M2: given every fan_state of the virtual board it moves a 40 mm ball with the
textbook model the project uses (Section 6.3, M4's plant model): the air pushes the ball
up with a force that grows with the square of its speed relative to the ball,

    a = g * (x * |x| - 1),    x = rpm / hover_rpm + top_gain * top_power - v / v_terminal

and the ball rests on the bottom grille and stops at the top grille. The numbers are
placeholders, not measurements; the tests only need a ball that floats, rises and sinks.
"""
from __future__ import annotations

import random

G_MM_S2 = 9810.0


class SimBallHeights:
    enabled = True

    def __init__(self, hover_rpm: float = 3000.0, v_terminal_mm_s: float = 2500.0, top_gain: float = 0.06,
                 floor_mm: float = 20.0, ceiling_mm: float = 980.0, noise_mm: float = 0.5, seed: int = 1) -> None:
        self.hover, self.vt, self.top_gain = hover_rpm, v_terminal_mm_s, top_gain
        self.floor, self.ceiling = floor_mm, ceiling_mm
        self.noise = noise_mm
        self.rng = random.Random(seed)
        self.h, self.v = floor_mm, 0.0
        self.t: float | None = None

    def _move(self, rpm: float, top_pm: float, dt: float) -> None:
        for _ in range(10):                                    # 1 ms steps inside one 10 ms sample
            x = rpm / self.hover + self.top_gain * top_pm / 1000.0 - self.v / self.vt
            a = G_MM_S2 * (x * abs(x) - 1.0)
            self.v += a * dt / 10
            self.h += self.v * dt / 10
            if self.h <= self.floor:
                self.h, self.v = self.floor, max(0.0, self.v)
            if self.h >= self.ceiling:
                self.h, self.v = self.ceiling, min(0.0, self.v)

    def now(self, sample=None) -> float | str:
        if sample is None:
            return round(self.h, 1)
        if self.t is not None:
            dt = sample.t_s - self.t
            if 0 < dt < 0.1:
                self._move(sample.rpm, sample.top_pm, dt)
        self.t = sample.t_s
        return round(self.h + self.rng.gauss(0.0, self.noise), 1)

"""Stand-in for the zone game of the game board (M5, contract 1.1.0) and a simulated player.

Only for demo flights: the game is M5's and M3's. Seven LED strips beside the tube split the
game range into six equal zones: the lowest strip is 10 cm above the bottom of the tube, the
highest 10 cm below its top (the twin draws them from the same heights,
``twin/src/dimension_sheet.json``).
The game board picks a target zone; the player holds the ball there with a potentiometer that
sets the bottom blower directly. Three seconds in the zone scores a point and a new zone is
picked; a game lasts 60 s. In every phase but ``playing`` the knob reads 0 and the ball rests
on the grille.

The rules follow M5's game core (``game_core.c``: countdown 3 s, hold 3 s, game 60 s,
5 mm hysteresis when leaving a zone). The player is a person turning a knob: they see the
ball a moment late, turn the knob at a limited speed and never hold it perfectly still.
"""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass, field

import numpy as np

from . import wire

STRIPS = 7
ZONES = STRIPS - 1
# Heights of the lowest and highest strip (mm, ball height scale): the game range of M5,
# 10 cm inside each end of the tube.
LOWEST_STRIP_MM = 100.0
HIGHEST_STRIP_MM = 900.0


@dataclass
class ZoneGame:
    """The game board's rules, fed with the ball height once per frame."""

    low_mm: float
    high_mm: float
    rng: np.random.Generator
    countdown_s: float = 3.0
    game_s: float = 60.0
    hold_s: float = 3.0
    hysteresis_mm: float = 5.0
    phase: str = wire.GAME_WAITING
    zone: int = 0
    in_zone: bool = False
    held_s: float = 0.0
    score: int = 0
    _phase_since: float = 0.0

    def strip_mm(self, index: int) -> float:
        """Height of strip ``index`` (0 = lowest): the strips are evenly spaced."""
        return self.low_mm + (self.high_mm - self.low_mm) * index / ZONES

    def zone_centre_mm(self, zone: int) -> float:
        return (self.strip_mm(zone) + self.strip_mm(zone + 1)) / 2.0

    def start(self, t: float) -> None:
        """The player presses start: countdown, then a new game."""
        self.phase = wire.GAME_COUNTDOWN
        self._phase_since = t
        self.score = 0
        self.held_s = 0.0
        self.in_zone = False
        self.zone = int(self.rng.integers(ZONES))

    def stop(self) -> None:
        self.phase = wire.GAME_WAITING
        self.in_zone = False
        self.held_s = 0.0

    def _inside(self, height_mm: float) -> bool:
        margin = self.hysteresis_mm if self.in_zone else 0.0
        low = self.strip_mm(self.zone) - margin
        high = self.strip_mm(self.zone + 1) + margin
        return low <= height_mm <= high

    def step(self, t: float, frame_s: float, height_mm: float) -> None:
        if self.phase == wire.GAME_COUNTDOWN and t - self._phase_since >= self.countdown_s:
            self.phase = wire.GAME_PLAYING
            self._phase_since = t
        if self.phase != wire.GAME_PLAYING:
            self.in_zone = False
            return
        if t - self._phase_since >= self.game_s:
            self.phase = wire.GAME_OVER
            self._phase_since = t
            self.in_zone = False
            self.held_s = 0.0
            return
        self.in_zone = self._inside(height_mm)
        self.held_s = self.held_s + frame_s if self.in_zone else 0.0
        if self.held_s >= self.hold_s:
            self.score += 1
            self.held_s = 0.0
            self.in_zone = False
            self.zone = int((self.zone + 1 + self.rng.integers(ZONES - 1)) % ZONES)


@dataclass
class SimulatedPlayer:
    """A person on the potentiometer: late, with a limited turning speed and a shaky hand.

    The knob is in per mille of the highest blower speed (``knob_pm`` of ``game_out``).
    """

    hover_pm: float
    rng: np.random.Generator
    reaction_s: float = 0.3
    turn_pm_s: float = 1500.0
    kp_pm_mm: float = 0.3
    kd_pm_mm_s: float = 0.12
    ki_pm_mm_s: float = 0.02
    shake_pm: float = 4.0
    knob_pm: float = 0.0
    _seen: deque[tuple[float, float]] = field(default_factory=deque)
    _integral: float = 0.0

    def reset(self) -> None:
        self.knob_pm = 0.0
        self._seen.clear()
        self._integral = 0.0

    def turn(self, t: float, frame_s: float, height_mm: float, goal_mm: float) -> float:
        """The knob after one frame of play; the player reacts to what they saw earlier."""
        self._seen.append((t, height_mm))
        # What the player has seen by now: the ball as it was reaction_s ago, and its speed
        # over the 0.1 s before that.
        while len(self._seen) > 2 and self._seen[1][0] <= t - self.reaction_s - 0.1:
            self._seen.popleft()
        seen = [sample for sample in self._seen if sample[0] <= t - self.reaction_s]
        (t1, h1) = seen[-1] if seen else self._seen[0]
        (t0, h0_early) = self._seen[0]
        velocity = (h1 - h0_early) / (t1 - t0) if t1 > t0 else 0.0
        h0 = h1
        error = goal_mm - h0
        self._integral = min(max(self._integral + self.ki_pm_mm_s * error * frame_s, -80.0), 80.0)
        wanted = (
            self.hover_pm
            + self.kp_pm_mm * error
            - self.kd_pm_mm_s * velocity
            + self._integral
            + self.rng.normal(0.0, self.shake_pm)
        )
        step = self.turn_pm_s * frame_s
        self.knob_pm += min(max(wanted - self.knob_pm, -step), step)
        self.knob_pm = min(max(self.knob_pm, 0.0), 1000.0)
        return self.knob_pm

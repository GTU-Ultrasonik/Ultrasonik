"""Feasibility check: can the ball follow a target motion?

The plant model gives the largest upward and the largest downward acceleration the
blowers can give the ball. Both depend on how fast the ball already moves, because the
push depends on the air speed relative to the ball:

    a_max(v) = g * (x_high * |x_high| - 1)     with x_high = n_high / n_h - v / v_t
    a_min(v) = g * (x_low  * |x_low|  - 1)     with x_low  = n_low  / n_h - v / v_t

``n_high`` and ``n_low`` are the highest and lowest blower speeds the motion may use.
A motion is feasible when its acceleration stays between a_min(v) and a_max(v) at every
moment. A steady shape may use only a share of the speed range above and below the hover
speed (``steady_share``); the rest is kept for the height controller and for changes.
"""

from __future__ import annotations

import math
from dataclasses import dataclass

import numpy as np

from .model import G_MM_S2, ModelParameters, ball_acceleration

# Number of samples along one half-cosine or one smooth step.
_SAMPLES = 65
_UNIT = np.linspace(0.0, 1.0, _SAMPLES)
_SIN = np.sin(np.pi * _UNIT)
_COS = np.cos(np.pi * _UNIT)


@dataclass(frozen=True)
class SpeedWindow:
    """Lowest and highest effective blower speed a motion may use (rpm)."""

    low_rpm: float
    high_rpm: float


@dataclass(frozen=True)
class Violation:
    """The worst moment of a motion the ball cannot follow."""

    upward: bool
    needed_mm_s2: float
    allowed_mm_s2: float
    velocity_mm_s: float

    def describe(self, what: str) -> str:
        limit = "largest upward" if self.upward else "largest downward"
        return (
            f"{what} needs an acceleration of {self.needed_mm_s2:+.0f} mm/s^2 "
            f"while moving at {self.velocity_mm_s:+.0f} mm/s; the {limit} acceleration "
            f"of the model there is {self.allowed_mm_s2:+.0f} mm/s^2"
        )


def max_assist_level(assist_setting: int) -> int:
    """Highest top-blower assist level (0 to 3) that an assist setting (0 to 1000) permits."""
    return min(3, max(0, math.floor(3.0 * assist_setting / 1000.0 + 0.5)))


def speed_window(model: ModelParameters, share: float, assist_setting: int = 0) -> SpeedWindow:
    """Speed range a motion may use: ``share`` of the range above and below hover."""
    highest = model.bottom_max_rpm + model.assist_speed_equivalent(max_assist_level(assist_setting))
    return SpeedWindow(
        low_rpm=model.hover_rpm - share * (model.hover_rpm - model.bottom_min_rpm),
        high_rpm=model.hover_rpm + share * (highest - model.hover_rpm),
    )


def speed_headroom(model: ModelParameters) -> float:
    """Smaller of the speed ranges above and below hover, as a fraction of the hover speed."""
    above = (model.bottom_max_rpm - model.hover_rpm) / model.hover_rpm
    below = (model.hover_rpm - model.bottom_min_rpm) / model.hover_rpm
    return min(above, below)


def check_motion(
    model: ModelParameters, window: SpeedWindow, velocity: np.ndarray, acceleration: np.ndarray
) -> Violation | None:
    """Checks sampled velocities and accelerations against the model's limits."""
    allowed_up = ball_acceleration(model, window.high_rpm, velocity)
    allowed_down = ball_acceleration(model, window.low_rpm, velocity)
    over = acceleration - allowed_up
    under = allowed_down - acceleration
    worst_over = int(np.argmax(over))
    worst_under = int(np.argmax(under))
    if over[worst_over] <= 0.0 and under[worst_under] <= 0.0:
        return None
    if over[worst_over] >= under[worst_under]:
        index, upward, allowed = worst_over, True, allowed_up
    else:
        index, upward, allowed = worst_under, False, allowed_down
    return Violation(
        upward=upward,
        needed_mm_s2=float(acceleration[index]),
        allowed_mm_s2=float(allowed[index]),
        velocity_mm_s=float(velocity[index]),
    )


def half_cosine_motion(distance_mm: float, rate_per_s: float) -> tuple[np.ndarray, np.ndarray]:
    """Velocity and acceleration along a half-cosine move.

    ``distance_mm`` is positive for a rise and negative for a fall. ``rate_per_s`` is one
    divided by the duration of the move.
    """
    velocity = distance_mm * (math.pi / 2.0) * rate_per_s * _SIN
    acceleration = distance_mm * (math.pi**2 / 2.0) * rate_per_s**2 * _COS
    return velocity, acceleration


def check_half_cosine(
    model: ModelParameters, window: SpeedWindow, distance_mm: float, rate_per_s: float
) -> Violation | None:
    velocity, acceleration = half_cosine_motion(distance_mm, rate_per_s)
    return check_motion(model, window, velocity, acceleration)


def polynomial_motion(
    coefficients: tuple[float, ...], duration_s: float
) -> tuple[np.ndarray, np.ndarray]:
    """Velocity and acceleration of p(tau) = sum(c[i] * tau**i) sampled over its duration."""
    tau = _UNIT * duration_s
    velocity = np.zeros_like(tau)
    acceleration = np.zeros_like(tau)
    for power in range(len(coefficients) - 1, 0, -1):
        velocity = velocity * tau + power * coefficients[power]
    for power in range(len(coefficients) - 1, 1, -1):
        acceleration = acceleration * tau + power * (power - 1) * coefficients[power]
    return velocity, acceleration


def gentle_limits(model: ModelParameters, share: float) -> tuple[float, float]:
    """Velocity and acceleration limits of an extra motion that may use ``share`` of the range.

    Half of the share is given to the velocity (which shifts the relative air speed) and
    half to the acceleration. Returns (velocity limit in mm/s, acceleration limit in mm/s^2).
    """
    budget = share * speed_headroom(model)
    return model.terminal_velocity_mm_s * budget / 2.0, G_MM_S2 * budget

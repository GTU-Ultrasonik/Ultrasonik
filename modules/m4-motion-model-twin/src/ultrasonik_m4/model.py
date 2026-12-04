"""Plant model of the rig: blowers, air and ball (Section 7.3 of the documentation).

The model has four parts:

1. Bottom blower: its speed follows the wanted speed with a first-order lag
   (time constant ``tau_bottom_s``).
2. Air: the air speed in the tube is proportional to the bottom blower speed, plus a term
   for the top blower. The top blower has no speed signal, so its term is driven by its
   applied power through a first-order lag (``tau_top_s``).
3. Push: the air pushes the ball upward with a force that grows with the square of the
   air speed relative to the ball.
4. Weight: gravity pulls the ball down.

Written with the hover speed ``n_h`` (the bottom blower speed that holds the ball still)
and the terminal velocity ``v_t`` (the air speed that holds the ball still), the motion is

    n_eff = n_bottom + top_gain * top_effect / 1000        effective blower speed (rpm)
    x     = n_eff / n_h - v / v_t                           relative air speed (1 at hover)
    dv/dt = g * (x * |x| - 1)                               ball acceleration (mm/s^2)
    dh/dt = v                                               ball velocity (mm/s)

``top_effect`` is the top blower's applied power (per mille) after its lag.

Every function below uses only plain arithmetic, so it works on single numbers (the ghost
ball, the simulator) and on NumPy arrays (the fitting program) alike.
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any

# Standard gravity in mm/s^2.
G_MM_S2 = 9806.65


class ModelError(ValueError):
    """A set of model coefficients is not physically meaningful."""


@dataclass(frozen=True)
class ModelParameters:
    """Coefficients and limits of the plant model.

    hover_rpm:               bottom blower speed that holds the ball still (rpm)
    terminal_velocity_mm_s:  air speed in the tube that holds the ball still (mm/s)
    tau_bottom_s:            time constant of the bottom blower speed (s)
    top_gain_rpm:            effect of the top blower at full power, expressed as the
                             bottom blower speed that would move the same air (rpm)
    tau_top_s:               time constant of the top blower's effect (s)
    bottom_min_rpm:          lowest speed at which the bottom blower turns steadily (rpm)
    bottom_max_rpm:          highest bottom blower speed allowed (rpm)
    assist_duty_permille:    applied power of the top blower at assist levels 0 to 3
    """

    hover_rpm: float
    terminal_velocity_mm_s: float
    tau_bottom_s: float
    top_gain_rpm: float
    tau_top_s: float
    bottom_min_rpm: float
    bottom_max_rpm: float
    assist_duty_permille: tuple[int, ...] = (0, 400, 700, 1000)

    def __post_init__(self) -> None:
        positive = {
            "hover_rpm": self.hover_rpm,
            "terminal_velocity_mm_s": self.terminal_velocity_mm_s,
            "tau_bottom_s": self.tau_bottom_s,
            "tau_top_s": self.tau_top_s,
            "bottom_max_rpm": self.bottom_max_rpm,
        }
        for name, value in positive.items():
            if not (isinstance(value, (int, float)) and math.isfinite(value) and value > 0):
                raise ModelError(f"{name} must be a positive number, got {value!r}")
        if not (math.isfinite(self.top_gain_rpm) and self.top_gain_rpm >= 0):
            raise ModelError(f"top_gain_rpm must not be negative, got {self.top_gain_rpm!r}")
        if not (math.isfinite(self.bottom_min_rpm) and self.bottom_min_rpm >= 0):
            raise ModelError(f"bottom_min_rpm must not be negative, got {self.bottom_min_rpm!r}")
        if not self.bottom_min_rpm < self.hover_rpm < self.bottom_max_rpm:
            raise ModelError(
                "the hover speed must lie between bottom_min_rpm and bottom_max_rpm "
                f"({self.bottom_min_rpm} < {self.hover_rpm} < {self.bottom_max_rpm} is false)"
            )
        duties = tuple(int(duty) for duty in self.assist_duty_permille)
        if len(duties) != 4 or duties[0] != 0 or list(duties) != sorted(duties):
            raise ModelError("assist_duty_permille needs four rising values starting at 0")
        if duties[-1] > 1000:
            raise ModelError("assist_duty_permille cannot exceed 1000")
        object.__setattr__(self, "assist_duty_permille", duties)

    def top_speed_equivalent(self, top_effect_permille: Any) -> Any:
        """Bottom blower speed that moves the same air as the top blower does (rpm)."""
        return self.top_gain_rpm * top_effect_permille / 1000.0

    def assist_speed_equivalent(self, level: int) -> float:
        """Speed equivalent of the top blower at an assist level, once it has spun up (rpm)."""
        return self.top_speed_equivalent(self.assist_duty_permille[level])


# Textbook values used until a model parameter file fitted to the rig exists.
#   hover speed:        typical small 12 V centrifugal blower at part load
#   terminal velocity:  about 21 Pa across a 40 mm ball in a 46 mm tube
#   blower lag:         "roughly 100 ms" (documentation, Section 2.5)
BUILTIN_PARAMETERS = ModelParameters(
    hover_rpm=3000.0,
    terminal_velocity_mm_s=1500.0,
    tau_bottom_s=0.10,
    top_gain_rpm=600.0,
    tau_top_s=0.30,
    bottom_min_rpm=1000.0,
    bottom_max_rpm=4500.0,
)


def relative_air_speed(params: ModelParameters, effective_rpm: Any, velocity: Any) -> Any:
    """Air speed relative to the ball, divided by the terminal velocity (1 at hover)."""
    return effective_rpm / params.hover_rpm - velocity / params.terminal_velocity_mm_s


def ball_acceleration(params: ModelParameters, effective_rpm: Any, velocity: Any) -> Any:
    """Acceleration of the ball (mm/s^2) for an effective blower speed and a ball velocity."""
    x = relative_air_speed(params, effective_rpm, velocity)
    return G_MM_S2 * (x * abs(x) - 1.0)


def required_speed(params: ModelParameters, acceleration: float, velocity: float) -> float:
    """Effective blower speed (rpm) that gives the ball this acceleration at this velocity.

    This is the model solved for the speed: it is the basis of the feed-forward.
    """
    ratio = 1.0 + acceleration / G_MM_S2
    x = math.sqrt(ratio) if ratio >= 0.0 else -math.sqrt(-ratio)
    return params.hover_rpm * (x + velocity / params.terminal_velocity_mm_s)


def steady_velocity(params: ModelParameters, effective_rpm: Any) -> Any:
    """Velocity the ball settles at when the blowers hold a constant effective speed (mm/s)."""
    return params.terminal_velocity_mm_s * (effective_rpm / params.hover_rpm - 1.0)


def bottom_speed_after(params: ModelParameters, speed: Any, wanted: Any, dt: Any) -> Any:
    """Bottom blower speed after ``dt`` seconds with a constant wanted speed (exact lag)."""
    return wanted + (speed - wanted) * _exp(-dt / params.tau_bottom_s)


def _exp(value: Any) -> Any:
    try:
        return math.exp(value)
    except TypeError:
        import numpy as np

        return np.exp(value)


def _derivatives(
    params: ModelParameters, velocity: Any, top_effect: Any, bottom_rpm: Any, top_power: Any
) -> tuple[Any, Any]:
    """Time derivatives of the ball velocity and of the top blower's effect."""
    effective = bottom_rpm + params.top_speed_equivalent(top_effect)
    return (
        ball_acceleration(params, effective, velocity),
        (top_power - top_effect) / params.tau_top_s,
    )


def rk4_ball_step(
    params: ModelParameters,
    height: Any,
    velocity: Any,
    top_effect: Any,
    bottom_rpm_start: Any,
    bottom_rpm_end: Any,
    top_power_start: Any,
    top_power_end: Any,
    dt: Any,
) -> tuple[Any, Any, Any]:
    """Advances height, velocity and top effect by ``dt`` seconds (classic Runge-Kutta).

    The blower speed and the top power change linearly from their start to their end
    value during the step. Grilles are not handled here; see ``advance_ball``.
    """
    bottom_mid = 0.5 * (bottom_rpm_start + bottom_rpm_end)
    top_mid = 0.5 * (top_power_start + top_power_end)
    half = 0.5 * dt

    a1, p1 = _derivatives(params, velocity, top_effect, bottom_rpm_start, top_power_start)
    v2 = velocity + half * a1
    a2, p2 = _derivatives(params, v2, top_effect + half * p1, bottom_mid, top_mid)
    v3 = velocity + half * a2
    a3, p3 = _derivatives(params, v3, top_effect + half * p2, bottom_mid, top_mid)
    v4 = velocity + dt * a3
    a4, p4 = _derivatives(params, v4, top_effect + dt * p3, bottom_rpm_end, top_power_end)

    sixth = dt / 6.0
    new_height = height + sixth * (velocity + 2.0 * v2 + 2.0 * v3 + v4)
    new_velocity = velocity + sixth * (a1 + 2.0 * a2 + 2.0 * a3 + a4)
    new_top_effect = top_effect + sixth * (p1 + 2.0 * p2 + 2.0 * p3 + p4)
    return new_height, new_velocity, new_top_effect


@dataclass
class BallState:
    """State of the ball model: height (mm), velocity (mm/s), top blower effect (per mille)."""

    height_mm: float
    velocity_mm_s: float = 0.0
    top_effect: float = 0.0


def advance_ball(
    params: ModelParameters,
    state: BallState,
    bottom_rpm_start: float,
    bottom_rpm_end: float,
    top_power_start: float,
    top_power_end: float,
    dt: float,
    floor_mm: float,
    ceiling_mm: float,
    max_step_s: float = 0.010,
) -> BallState:
    """Advances the ball by ``dt`` seconds and keeps it between the two grilles.

    The step is split into equal parts no longer than ``max_step_s``. The inputs are the
    blower speed and top power at the start and at the end of the step.
    """
    if dt <= 0.0:
        return BallState(state.height_mm, state.velocity_mm_s, state.top_effect)
    parts = max(1, math.ceil(dt / max_step_s - 1e-9))
    step = dt / parts
    height, velocity, top_effect = state.height_mm, state.velocity_mm_s, state.top_effect
    for index in range(parts):
        begin = index / parts
        end = (index + 1) / parts
        height, velocity, top_effect = rk4_ball_step(
            params,
            height,
            velocity,
            top_effect,
            bottom_rpm_start + (bottom_rpm_end - bottom_rpm_start) * begin,
            bottom_rpm_start + (bottom_rpm_end - bottom_rpm_start) * end,
            top_power_start + (top_power_end - top_power_start) * begin,
            top_power_start + (top_power_end - top_power_start) * end,
            step,
        )
        if height <= floor_mm:
            height = floor_mm
            velocity = max(velocity, 0.0)
        elif height >= ceiling_mm:
            height = ceiling_mm
            velocity = min(velocity, 0.0)
    return BallState(height, velocity, top_effect)


class PlantSimulator:
    """The whole plant for simulations: bottom blower lag, top blower and ball.

    It stands in for the real rig (and for M1) in the stand-alone tests of M4.
    """

    def __init__(
        self,
        params: ModelParameters,
        height_mm: float,
        floor_mm: float,
        ceiling_mm: float,
        bottom_rpm: float | None = None,
    ) -> None:
        self.params = params
        self.floor_mm = floor_mm
        self.ceiling_mm = ceiling_mm
        self.bottom_rpm = params.hover_rpm if bottom_rpm is None else float(bottom_rpm)
        self.top_power = 0.0
        self.ball = BallState(height_mm=height_mm)

    def step(self, wanted_bottom_rpm: float, top_power: float, dt: float) -> None:
        """Advances the plant by ``dt`` seconds with constant commands."""
        wanted = min(max(wanted_bottom_rpm, 0.0), self.params.bottom_max_rpm)
        start_rpm = self.bottom_rpm
        end_rpm = bottom_speed_after(self.params, start_rpm, wanted, dt)
        self.ball = advance_ball(
            self.params,
            self.ball,
            start_rpm,
            end_rpm,
            top_power,
            top_power,
            dt,
            self.floor_mm,
            self.ceiling_mm,
            max_step_s=0.002,
        )
        self.bottom_rpm = end_rpm
        self.top_power = top_power

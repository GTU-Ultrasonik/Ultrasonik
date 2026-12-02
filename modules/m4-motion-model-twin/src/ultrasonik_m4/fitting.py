"""Fits the plant model to a characterization dataset with SciPy least squares.

The fit runs in three steps, each using the part of the dataset that determines it:

1. Speed limits: the lowest and highest steady speed of the speed-sweep runs.
2. Bottom blower lag ``tau_bottom_s``: every run is replayed through the first-order lag
   and compared with the measured speed.
3. Ball coefficients ``hover_rpm``, ``terminal_velocity_mm_s``, ``top_gain_rpm`` and
   ``tau_top_s``: every run with a ball is replayed through the ball model, driven by the
   measured blower speed and top power, and compared with the measured height.

In step 3 the unknown start height of each run is removed by comparing the shapes of the
simulated and measured curves (their mean difference is subtracted), and the start
velocity is the steady velocity of the model at the run's first blower speed. Runs should
therefore begin with a short stretch at constant speed, and the ball must stay clear of
the grilles.

Heights from the camera arrive late (camera and filter of M2). ``fit_model`` undoes a
known constant delay before fitting (``camera_delay_s``); left in, the delay would be hidden
in the coefficients. Between two samples the measured blower speed is taken as a straight line
(it is a continuous quantity), while the top power of a sample holds until the next
sample (it is a switched command).
"""

from __future__ import annotations

from collections.abc import Sequence
from dataclasses import dataclass, field

import numpy as np
from scipy.optimize import least_squares

from .dataset import TEST_SPEED_SWEEP, Run, shift_for_delay
from .model import BUILTIN_PARAMETERS, ModelError, ModelParameters, rk4_ball_step

COEFFICIENT_NAMES = (
    "hover_rpm",
    "terminal_velocity_mm_s",
    "tau_bottom_s",
    "top_gain_rpm",
    "tau_top_s",
)


class FitError(RuntimeError):
    """The dataset does not allow a usable fit."""


@dataclass
class FitResult:
    parameters: ModelParameters
    height_rms_mm: float
    speed_rms_rpm: float
    ball_runs: int
    speed_runs: int
    fitted: tuple[str, ...]
    kept: tuple[str, ...]
    notes: list[str] = field(default_factory=list)
    camera_delay_s: float = 0.0

    def summary(self) -> dict:
        return {
            "height_rms_mm": round(self.height_rms_mm, 3),
            "speed_rms_rpm": round(self.speed_rms_rpm, 2),
            "ball_runs": self.ball_runs,
            "speed_runs": self.speed_runs,
            "fitted": list(self.fitted),
            "kept_from_start_values": list(self.kept),
            "camera_delay_ms": round(self.camera_delay_s * 1000.0, 1),
            "notes": list(self.notes),
        }


class _Trial:
    """Ball coefficients during the search (no range checks, unlike ModelParameters)."""

    def __init__(
        self, hover_rpm: float, terminal_velocity: float, top_gain: float, tau_top: float
    ) -> None:
        self.hover_rpm = hover_rpm
        self.terminal_velocity_mm_s = terminal_velocity
        self.top_gain_rpm = top_gain
        self.tau_top_s = tau_top

    def top_speed_equivalent(self, top_effect):
        return self.top_gain_rpm * top_effect / 1000.0


# --- Step 1: speed limits ---------------------------------------------------------------


def _plateau_speeds(run: Run) -> list[float]:
    """Median measured speed over the second half of every constant-command stretch."""
    edges = np.flatnonzero(np.diff(run.wanted_rpm) != 0.0) + 1
    bounds = [0, *edges.tolist(), len(run.wanted_rpm)]
    speeds = []
    for begin, end in zip(bounds, bounds[1:], strict=False):
        if end - begin >= 6:
            middle = begin + (end - begin) // 2
            speeds.append(float(np.median(run.bottom_rpm[middle:end])))
    return speeds


def fit_speed_limits(runs: Sequence[Run]) -> tuple[float, float] | None:
    """Lowest and highest steady bottom-blower speed of the sweep runs, or ``None``."""
    speeds = [
        speed for run in runs if run.test == TEST_SPEED_SWEEP for speed in _plateau_speeds(run)
    ]
    if len(speeds) < 2:
        return None
    return min(speeds), max(speeds)


# --- Step 2: bottom blower lag -------------------------------------------------------------


def _lag_residuals(tau: float, runs: Sequence[Run]) -> np.ndarray:
    parts = []
    for run in runs:
        steps = np.diff(run.time_s)
        keep = np.exp(-steps / tau)
        wanted = run.wanted_rpm.tolist()
        factors = keep.tolist()
        speed = float(np.mean(run.bottom_rpm[:3]))
        simulated = [speed]
        for index, factor in enumerate(factors):
            speed = wanted[index] + (speed - wanted[index]) * factor
            simulated.append(speed)
        parts.append(np.asarray(simulated) - run.bottom_rpm)
    return np.concatenate(parts)


def fit_bottom_lag(runs: Sequence[Run], start: float) -> tuple[float, float]:
    """Returns (tau_bottom_s, rms speed error in rpm) from runs whose wanted speed changes."""
    moving = [run for run in runs if np.ptp(run.wanted_rpm) > 0.0 and len(run.time_s) >= 10]
    if not moving:
        raise FitError("no run changes the wanted bottom-blower speed; the lag cannot be fitted")
    solution = least_squares(
        lambda x: _lag_residuals(float(x[0]), moving),
        x0=[start],
        bounds=([0.005], [5.0]),
        x_scale=[start],
    )
    residuals = _lag_residuals(float(solution.x[0]), moving)
    return float(solution.x[0]), float(np.sqrt(np.mean(residuals**2)))


# --- Step 3: ball coefficients ---------------------------------------------------------------


@dataclass
class _Packed:
    """Runs with a ball, padded to one length so they can be simulated side by side."""

    steps: np.ndarray  # (runs, samples-1) time steps; 0 where a run has ended
    speed: np.ndarray  # (runs, samples) measured bottom speed
    power: np.ndarray  # (runs, samples) applied top power
    height: np.ndarray  # (runs, samples) measured height, NaN where missing
    valid: np.ndarray  # (runs, samples) True where the height is valid


def _pack(runs: Sequence[Run]) -> _Packed:
    longest = max(len(run.time_s) for run in runs)
    count = len(runs)
    steps = np.zeros((count, longest - 1))
    speed = np.zeros((count, longest))
    power = np.zeros((count, longest))
    height = np.full((count, longest), np.nan)
    for row, run in enumerate(runs):
        size = len(run.time_s)
        steps[row, : size - 1] = np.diff(run.time_s)
        speed[row, :size] = run.bottom_rpm
        speed[row, size:] = run.bottom_rpm[-1]
        power[row, :size] = run.top_power
        power[row, size:] = run.top_power[-1]
        height[row, :size] = run.height_mm
    return _Packed(steps, speed, power, height, np.isfinite(height))


def _simulate_packed(trial: _Trial, packed: _Packed) -> np.ndarray:
    """Simulated heights of all packed runs, each starting at height 0."""
    count, samples = packed.speed.shape
    first_speed = packed.speed[:, 0] + trial.top_speed_equivalent(packed.power[:, 0])
    velocity = trial.terminal_velocity_mm_s * (first_speed / trial.hover_rpm - 1.0)
    height = np.zeros(count)
    top_effect = packed.power[:, 0].copy()
    simulated = np.zeros((count, samples))
    for index in range(samples - 1):
        height, velocity, top_effect = rk4_ball_step(
            trial,  # type: ignore[arg-type]
            height,
            velocity,
            top_effect,
            packed.speed[:, index],
            packed.speed[:, index + 1],
            packed.power[:, index],
            packed.power[:, index],
            packed.steps[:, index],
        )
        simulated[:, index + 1] = height
    return simulated


def _ball_residuals(trial: _Trial, packed: _Packed) -> np.ndarray:
    simulated = _simulate_packed(trial, packed)
    difference = np.where(packed.valid, simulated - packed.height, 0.0)
    counts = packed.valid.sum(axis=1)
    offset = difference.sum(axis=1) / np.maximum(counts, 1)
    return (difference - offset[:, None])[packed.valid]


def fit_ball(
    runs: Sequence[Run], start: ModelParameters
) -> tuple[dict[str, float], float, tuple[str, ...]]:
    """Returns (ball coefficients, rms height error in mm, names actually fitted)."""
    ball_runs = [run for run in runs if run.has_ball]
    if not ball_runs:
        raise FitError("the dataset has no run with ball heights; the ball cannot be fitted")
    packed = _pack(ball_runs)
    with_top = bool(np.any(packed.power > 0.0))
    names = ["hover_rpm", "terminal_velocity_mm_s"]
    if with_top:
        names += ["top_gain_rpm", "tau_top_s"]
    start_values = np.array([getattr(start, name) for name in names], dtype=float)
    start_values = np.maximum(start_values, 1e-3)

    def trial_of(x: np.ndarray) -> _Trial:
        values = dict(zip(names, x.tolist(), strict=True))
        return _Trial(
            values["hover_rpm"],
            values["terminal_velocity_mm_s"],
            values.get("top_gain_rpm", start.top_gain_rpm),
            values.get("tau_top_s", start.tau_top_s),
        )

    lower = {"hover_rpm": 100.0, "terminal_velocity_mm_s": 300.0, "top_gain_rpm": 0.0}
    upper = {"hover_rpm": 50000.0, "terminal_velocity_mm_s": 30000.0, "top_gain_rpm": 50000.0}
    lower["tau_top_s"], upper["tau_top_s"] = 0.02, 5.0
    solution = least_squares(
        lambda x: _ball_residuals(trial_of(x), packed),
        x0=start_values,
        bounds=([lower[name] for name in names], [upper[name] for name in names]),
        x_scale=start_values,
    )
    residuals = _ball_residuals(trial_of(solution.x), packed)
    coefficients = dict(zip(names, (float(value) for value in solution.x), strict=True))
    return coefficients, float(np.sqrt(np.mean(residuals**2))), tuple(names)


# --- The whole fit -----------------------------------------------------------------------------


def fit_model(
    runs: Sequence[Run],
    start: ModelParameters = BUILTIN_PARAMETERS,
    camera_delay_s: float = 0.0,
) -> FitResult:
    """Fits every coefficient the dataset determines; the others keep their start values.

    ``camera_delay_s``: constant delay of the measured heights, undone before the fit."""
    notes: list[str] = []
    runs = [shift_for_delay(run, camera_delay_s) for run in runs]
    values = {
        "hover_rpm": start.hover_rpm,
        "terminal_velocity_mm_s": start.terminal_velocity_mm_s,
        "tau_bottom_s": start.tau_bottom_s,
        "top_gain_rpm": start.top_gain_rpm,
        "tau_top_s": start.tau_top_s,
        "bottom_min_rpm": start.bottom_min_rpm,
        "bottom_max_rpm": start.bottom_max_rpm,
    }
    fitted: list[str] = []

    limits = fit_speed_limits(runs)
    if limits is None:
        notes.append("no speed sweep in the dataset: speed limits kept from the start values")
    else:
        values["bottom_min_rpm"], values["bottom_max_rpm"] = limits
        fitted += ["bottom_min_rpm", "bottom_max_rpm"]

    values["tau_bottom_s"], speed_rms = fit_bottom_lag(runs, start.tau_bottom_s)
    fitted.append("tau_bottom_s")

    ball, height_rms, ball_names = fit_ball(runs, start)
    values.update(ball)
    fitted += list(ball_names)
    if "top_gain_rpm" not in ball_names:
        notes.append("the top blower is never on: its coefficients kept from the start values")

    try:
        parameters = ModelParameters(assist_duty_permille=start.assist_duty_permille, **values)
    except ModelError as error:
        raise FitError(f"the fitted coefficients are not usable: {error}") from error

    kept = tuple(name for name in values if name not in fitted)
    return FitResult(
        parameters=parameters,
        height_rms_mm=height_rms,
        speed_rms_rpm=speed_rms,
        ball_runs=sum(1 for run in runs if run.has_ball),
        speed_runs=sum(1 for run in runs if np.ptp(run.wanted_rpm) > 0.0),
        fitted=tuple(fitted),
        kept=kept,
        notes=notes,
        camera_delay_s=camera_delay_s,
    )


# --- Checking a fitted model on data it has not seen ---------------------------------------------


def prediction_error_rms(
    parameters: ModelParameters,
    runs: Sequence[Run],
    window_s: float = 2.0,
    camera_delay_s: float = 0.0,
) -> float:
    """RMS error (mm) of the predicted height over windows of ``window_s`` seconds.

    Each run with a ball is cut into windows. In every window the model starts from the
    measured height and predicts the rest of the window from the measured blower speeds
    alone. This is the check of requirement R4.6, to be done with steps that were not
    used for the fit.
    """
    trial = _Trial(
        parameters.hover_rpm,
        parameters.terminal_velocity_mm_s,
        parameters.top_gain_rpm,
        parameters.tau_top_s,
    )
    pieces: list[Run] = []
    for run in (shift_for_delay(run, camera_delay_s) for run in runs):
        if not run.has_ball:
            continue
        begin = 0
        while begin < len(run.time_s) - 5:
            end = int(np.searchsorted(run.time_s, run.time_s[begin] + window_s, side="right"))
            if end - begin >= 5:
                pieces.append(
                    Run(
                        run.run,
                        run.test,
                        run.time_s[begin:end],
                        run.wanted_rpm[begin:end],
                        run.bottom_rpm[begin:end],
                        run.top_power[begin:end],
                        run.height_mm[begin:end],
                    )
                )
            begin = end
    if not pieces:
        raise FitError("no run with ball heights to check the prediction on")
    packed = _pack(pieces)
    simulated = _simulate_packed(trial, packed)
    # Each window starts from the measured height (mean of its first three valid samples).
    start_height = np.array([np.nanmean(row[:3]) for row in packed.height])
    error = (simulated + start_height[:, None] - packed.height)[packed.valid]
    return float(np.sqrt(np.mean(error**2)))


def split_holdout(runs: Sequence[Run], every: int = 3) -> tuple[list[Run], list[Run]]:
    """Splits the runs with a ball: every ``every``-th one is kept back for checking."""
    training: list[Run] = []
    holdout: list[Run] = []
    ball_index = 0
    for run in runs:
        if run.has_ball:
            ball_index += 1
            if ball_index % every == 0:
                holdout.append(run)
                continue
        training.append(run)
    return training, holdout

"""Fits the plant model to a characterization dataset with SciPy least squares.

The fit runs in three steps, each using the part of the dataset that determines it:

1. Speed limits: the lowest and highest steady speed of the speed-sweep runs.
2. Bottom blower lag ``tau_bottom_s``: every run is replayed through the first-order lag
   and compared with the measured speed.
3. Ball coefficients ``hover_rpm``, ``terminal_velocity_mm_s``, ``top_gain_rpm`` and
   ``tau_top_s``: every run with a ball is replayed through the ball model, driven by the
   measured blower speed and top power, and compared with the measured height.

In step 3 the unknown start height of each run is removed by comparing the shapes of the
simulated and measured curves (their mean difference is subtracted). The start velocity of
each run is fitted too (one extra unknown per run, started at the steady velocity of the
model at the run's first blower speed), so a run need not begin at a steady speed. The
ball must stay clear of the grilles.

Heights from the camera arrive late (camera and filter of M2). ``fit_model`` undoes a
known constant delay before fitting (``camera_delay_s``); left in, the delay would be hidden
in the coefficients.

Besides the coefficients the fit reports how far it can be trusted: the relative standard
error of each ball coefficient and the correlation of every pair (from the Jacobian at the
solution), and the ratio of the height error to the measurement noise estimated from the
data. A ratio well above 1 means the rig does not follow the model, however good the
coefficients look. Between two samples the measured blower speed is taken as a straight line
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


# The speed a run's start velocity may take during the search, and its scale (mm/s).
START_VELOCITY_BOUND_MM_S = 3000.0
START_VELOCITY_SCALE_MM_S = 100.0
# Above these the fit adds a note: two coefficients the data cannot tell apart, and a height
# error clearly larger than the measurement noise (the rig does not follow the model).
CORRELATION_WARNING = 0.95
MISMATCH_WARNING = 2.0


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
    relative_error: dict[str, float] = field(default_factory=dict)
    correlation: dict[str, float] = field(default_factory=dict)
    camera_delay_s: float = 0.0
    height_noise_mm: float = float("nan")

    @property
    def mismatch_ratio(self) -> float:
        """Height error / measurement noise: about 1 when the rig follows the model."""
        if not np.isfinite(self.height_noise_mm) or self.height_noise_mm <= 0.0:
            return float("nan")
        return self.height_rms_mm / self.height_noise_mm

    def summary(self) -> dict:
        return {
            "height_rms_mm": round(self.height_rms_mm, 3),
            "speed_rms_rpm": round(self.speed_rms_rpm, 2),
            "ball_runs": self.ball_runs,
            "speed_runs": self.speed_runs,
            "fitted": list(self.fitted),
            "kept_from_start_values": list(self.kept),
            "camera_delay_ms": round(self.camera_delay_s * 1000.0, 1),
            "height_noise_mm": round(self.height_noise_mm, 3),
            "relative_error": {k: round(v, 4) for k, v in self.relative_error.items()},
            "correlation": {k: round(v, 3) for k, v in self.correlation.items()},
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


def _steady_start_velocity(trial: _Trial, packed: _Packed) -> np.ndarray:
    """Velocity of each run's ball if it starts at the steady velocity of its first speed."""
    first_speed = packed.speed[:, 0] + trial.top_speed_equivalent(packed.power[:, 0])
    return trial.terminal_velocity_mm_s * (first_speed / trial.hover_rpm - 1.0)


def _simulate_packed(
    trial: _Trial, packed: _Packed, start_velocity: np.ndarray | None = None
) -> np.ndarray:
    """Simulated heights of all packed runs, each starting at height 0.

    Each run starts at ``start_velocity`` (mm/s), or at the steady velocity of its first
    speed when it is not given."""
    count, samples = packed.speed.shape
    velocity = (
        _steady_start_velocity(trial, packed)
        if start_velocity is None
        else np.asarray(start_velocity, dtype=float).copy()
    )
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


def _ball_residuals(
    trial: _Trial, packed: _Packed, start_velocity: np.ndarray | None = None
) -> np.ndarray:
    simulated = _simulate_packed(trial, packed, start_velocity)
    difference = np.where(packed.valid, simulated - packed.height, 0.0)
    counts = packed.valid.sum(axis=1)
    offset = difference.sum(axis=1) / np.maximum(counts, 1)
    return (difference - offset[:, None])[packed.valid]


def _uncertainty(
    jacobian: np.ndarray, residuals: np.ndarray, values: np.ndarray, names: Sequence[str]
) -> tuple[dict[str, float], dict[str, float]]:
    """Relative standard errors and pairwise correlations of the first ``len(names)``
    unknowns, from the Jacobian at the solution (Gauss-Newton covariance)."""
    count, unknowns = jacobian.shape
    dof = max(count - unknowns, 1)
    variance = float(residuals @ residuals) / dof
    covariance = np.linalg.pinv(jacobian.T @ jacobian) * variance
    size = len(names)
    sigma = np.sqrt(np.clip(np.diag(covariance)[:size], 0.0, None))
    relative = {
        name: float(sigma[i] / abs(values[i])) if values[i] != 0.0 else float("inf")
        for i, name in enumerate(names)
    }
    correlation: dict[str, float] = {}
    for i in range(size):
        for j in range(i + 1, size):
            denominator = sigma[i] * sigma[j]
            value = float(covariance[i, j] / denominator) if denominator > 0.0 else 0.0
            correlation[f"{names[i]}~{names[j]}"] = value
    return relative, correlation


@dataclass
class BallFit:
    coefficients: dict[str, float]
    height_rms_mm: float
    names: tuple[str, ...]
    relative_error: dict[str, float]
    correlation: dict[str, float]


def fit_ball(runs: Sequence[Run], start: ModelParameters) -> BallFit:
    """Fits the ball coefficients and the start velocity of every run with a ball."""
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
    size = len(names)

    def trial_of(x: np.ndarray) -> _Trial:
        values = dict(zip(names, x[:size].tolist(), strict=True))
        return _Trial(
            values["hover_rpm"],
            values["terminal_velocity_mm_s"],
            values.get("top_gain_rpm", start.top_gain_rpm),
            values.get("tau_top_s", start.tau_top_s),
        )

    # One extra unknown per run: its start velocity, started at the steady velocity.
    start_velocity = _steady_start_velocity(trial_of(start_values), packed)
    x0 = np.concatenate([start_values, start_velocity])
    lower = {"hover_rpm": 100.0, "terminal_velocity_mm_s": 300.0, "top_gain_rpm": 0.0}
    upper = {"hover_rpm": 50000.0, "terminal_velocity_mm_s": 30000.0, "top_gain_rpm": 50000.0}
    lower["tau_top_s"], upper["tau_top_s"] = 0.02, 5.0
    runs_count = len(ball_runs)
    bound = START_VELOCITY_BOUND_MM_S
    solution = least_squares(
        lambda x: _ball_residuals(trial_of(x), packed, x[size:]),
        x0=np.clip(
            x0,
            [*[lower[n] for n in names], *[-bound] * runs_count],
            [*[upper[n] for n in names], *[bound] * runs_count],
        ),
        bounds=(
            [*[lower[name] for name in names], *[-bound] * runs_count],
            [*[upper[name] for name in names], *[bound] * runs_count],
        ),
        x_scale=np.concatenate([start_values, np.full(runs_count, START_VELOCITY_SCALE_MM_S)]),
    )
    residuals = _ball_residuals(trial_of(solution.x), packed, solution.x[size:])
    relative, correlation = _uncertainty(solution.jac, residuals, solution.x, names)
    coefficients = dict(zip(names, (float(value) for value in solution.x[:size]), strict=True))
    return BallFit(
        coefficients,
        float(np.sqrt(np.mean(residuals**2))),
        tuple(names),
        relative,
        correlation,
    )


def height_noise_mm(runs: Sequence[Run]) -> float:
    """Measurement noise of the heights (standard deviation, mm), from the data alone.

    Uses second differences of consecutive valid heights: for white noise of deviation s
    they have deviation s * sqrt(6), while the ball's own motion adds almost nothing at the
    camera's frame rate. A median-based estimate keeps single outliers from dominating.
    """
    parts = []
    for run in runs:
        if not run.has_ball:
            continue
        heights = run.height_mm
        valid = np.isfinite(heights[:-2]) & np.isfinite(heights[1:-1]) & np.isfinite(heights[2:])
        parts.append((heights[2:] - 2.0 * heights[1:-1] + heights[:-2])[valid])
    if not parts:
        return float("nan")
    second = np.concatenate(parts)
    # 1.4826 * median absolute deviation estimates a normal standard deviation.
    spread = 1.4826 * float(np.median(np.abs(second - np.median(second))))
    return spread / float(np.sqrt(6.0))


# --- The whole fit -----------------------------------------------------------------------------


def fit_model(
    runs: Sequence[Run],
    start: ModelParameters = BUILTIN_PARAMETERS,
    camera_delay_s: float = 0.0,
) -> FitResult:
    """Fits every coefficient the dataset determines; the others keep their start values.

    ``camera_delay_s``: constant delay of the measured heights, undone before the fit."""
    notes: list[str] = []
    noise = height_noise_mm(runs)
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

    ball = fit_ball(runs, start)
    values.update(ball.coefficients)
    fitted += list(ball.names)
    height_rms = ball.height_rms_mm
    if "top_gain_rpm" not in ball.names:
        notes.append("the top blower is never on: its coefficients kept from the start values")
    for pair, value in ball.correlation.items():
        if abs(value) > CORRELATION_WARNING:
            notes.append(
                f"{pair.replace('~', ' and ')} are correlated ({value:+.2f}): the dataset "
                "hardly tells them apart; add a test that moves one of them alone"
            )
    if np.isfinite(noise) and noise > 0.0 and height_rms / noise > MISMATCH_WARNING:
        notes.append(
            f"height error {height_rms:.1f} mm is {height_rms / noise:.1f} times the "
            f"measurement noise ({noise:.1f} mm): the rig does not follow the model well"
        )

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
        relative_error=ball.relative_error,
        correlation=ball.correlation,
        camera_delay_s=camera_delay_s,
        height_noise_mm=noise,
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

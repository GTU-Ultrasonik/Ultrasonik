"""Trajectory generator: target heights for the hold, sine and asymmetric-wave modes.

The target is the sum of two parts:

    target(t) = centre(t) + wave(t)

``centre(t)`` is the centre height. When the centre changes it moves along a smooth step
(a fifth-order polynomial that starts and ends with zero velocity and acceleration).

``wave(t)`` is zero in hold mode. In the wave modes every cycle is two half-cosines: a
rise from the last trough to the peak and a fall from the peak to the next trough,

    rise:  w = y0 + (upper - y0)     * (1 - cos(pi * s)) / 2      s = phase / rise_share
    fall:  w = upper - (upper+lower) * (1 - cos(pi * s)) / 2      s = (phase - rise_share)
                                                                      / (1 - rise_share)

with ``phase`` the position inside the cycle (0 at the trough, 1 at the next trough),
``upper`` the peak above the centre, ``lower`` the trough below the centre, ``y0`` the
trough the cycle starts from and ``rise_share`` the part of the period spent rising.
A half-cosine has zero velocity at both ends, so the wave has no corners.

- Sine mode:        upper = lower = upper amplitude, rise_share = 1/2. The two half-cosines
                    then join into  w = -A * cos(2 * pi * phase),  a pure sine.
- Asymmetric mode:  upper and lower amplitudes are separate and
                    rise_share = ratio / (1 + ratio), ratio = rise time / fall time.

Changes of settings never make the target jump:

- A frequency change keeps the phase: the frequency moves smoothly to its new value while
  the phase keeps counting, so position and velocity stay continuous.
- Amplitude, ratio and wave-type changes wait for the next lowest point (the next trough),
  where the new cycle simply starts from the trough that was reached.
- Leaving the wave modes brings the wave part smoothly to zero; entering them starts with a
  rise from the centre.
- Every change takes effect only after the last moment already handed out by ``sample``,
  so targets that were sent are never rewritten: every message agrees with the ones before.

All times are seconds on the generator's own clock; heights are millimetres.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, replace
from typing import Any, NamedTuple

from . import wire
from .config import M4Config
from .feasibility import (
    check_half_cosine,
    check_motion,
    gentle_limits,
    max_assist_level,
    polynomial_motion,
    speed_window,
)
from .model import ModelParameters, required_speed

WAVE_MODES = (wire.MODE_SINE, wire.MODE_ASYMMETRIC)
ALL_MODES = (wire.MODE_HOLD, wire.MODE_SINE, wire.MODE_ASYMMETRIC, wire.MODE_GAME)

_LONGEST_STEP_S = 300.0
_STRETCH = 1.15


@dataclass(frozen=True)
class Settings:
    """The settings an operator can change (Section 7.2)."""

    mode: str
    centre_mm: float
    upper_amplitude_mm: float
    lower_amplitude_mm: float
    frequency_hz: float
    rise_fall_ratio: float
    top_assist: int


@dataclass(frozen=True)
class WaveShape:
    """Shape of one wave cycle, relative to the centre."""

    upper: float
    lower: float
    rise_share: float


_FLAT = WaveShape(0.0, 0.0, 0.5)


def wave_shape(settings: Settings) -> WaveShape | None:
    """Cycle shape for the settings, or ``None`` when the mode has no wave."""
    if settings.mode == wire.MODE_SINE:
        amplitude = settings.upper_amplitude_mm
        return WaveShape(amplitude, amplitude, 0.5)
    if settings.mode == wire.MODE_ASYMMETRIC:
        ratio = settings.rise_fall_ratio
        return WaveShape(
            settings.upper_amplitude_mm, settings.lower_amplitude_mm, ratio / (1.0 + ratio)
        )
    return None


class TargetSample(NamedTuple):
    """Target height (mm), velocity (mm/s) and acceleration (mm/s^2) at one moment."""

    height: float
    velocity: float
    acceleration: float


class PointValues(NamedTuple):
    """What one target point carries besides its time."""

    height_mm: float
    feed_forward_rpm: int
    assist_level: int


class Decision(NamedTuple):
    """Answer to a requested change: accepted with the applied value, or refused with a reason."""

    accepted: bool
    applied: Any
    reason: str


class _Refusal(Exception):
    pass


@dataclass(frozen=True)
class Quintic:
    """Fifth-order polynomial move that ends at rest; constant after its duration."""

    t0: float
    duration: float
    coefficients: tuple[float, float, float, float, float, float]
    end_value: float

    @classmethod
    def constant(cls, t0: float, value: float) -> Quintic:
        return cls(t0, 0.0, (value, 0.0, 0.0, 0.0, 0.0, 0.0), value)

    @classmethod
    def to_rest(
        cls,
        t0: float,
        duration: float,
        position: float,
        velocity: float,
        acceleration: float,
        target: float,
    ) -> Quintic:
        """Move from a position, velocity and acceleration to rest at ``target``."""
        d = duration
        gap = target - position
        c3 = (20.0 * gap - 12.0 * velocity * d - 3.0 * acceleration * d * d) / (2.0 * d**3)
        c4 = (-30.0 * gap + 16.0 * velocity * d + 3.0 * acceleration * d * d) / (2.0 * d**4)
        c5 = (12.0 * gap - 6.0 * velocity * d - acceleration * d * d) / (2.0 * d**5)
        return cls(t0, d, (position, velocity, acceleration / 2.0, c3, c4, c5), target)

    @property
    def end(self) -> float:
        return self.t0 + self.duration

    def at(self, t: float) -> tuple[float, float, float]:
        tau = t - self.t0
        if tau >= self.duration:
            return self.end_value, 0.0, 0.0
        if tau < 0.0:
            tau = 0.0
        c0, c1, c2, c3, c4, c5 = self.coefficients
        position = c0 + tau * (c1 + tau * (c2 + tau * (c3 + tau * (c4 + tau * c5))))
        velocity = c1 + tau * (2.0 * c2 + tau * (3.0 * c3 + tau * (4.0 * c4 + tau * 5.0 * c5)))
        acceleration = 2.0 * c2 + tau * (6.0 * c3 + tau * (12.0 * c4 + tau * 20.0 * c5))
        return position, velocity, acceleration


@dataclass(frozen=True)
class _PhasePiece:
    """Phase of the wave from ``t0`` on: the frequency moves from f0 to f1 within ``ramp_s``."""

    t0: float
    cycles0: float
    f0: float
    f1: float
    ramp_s: float

    def at(self, t: float) -> tuple[float, float, float]:
        """Returns (cycles counted so far, frequency, rate of change of the frequency)."""
        dt = max(t - self.t0, 0.0)
        ramp = self.ramp_s
        if ramp <= 0.0 or dt >= ramp:
            ramp = max(ramp, 0.0)
            cycles = self.cycles0 + self.f0 * ramp + (self.f1 - self.f0) * ramp / 2.0
            return cycles + self.f1 * (dt - ramp), self.f1, 0.0
        u = dt / ramp
        change = self.f1 - self.f0
        cycles = self.cycles0 + self.f0 * dt + change * ramp * (u**3 - u**4 / 2.0)
        frequency = self.f0 + change * (3.0 * u * u - 2.0 * u**3)
        return cycles, frequency, change * 6.0 * u * (1.0 - u) / ramp


@dataclass
class _WaveRun:
    """A running wave: its phase over time and the shape of each cycle."""

    t_start: float
    phase: list[_PhasePiece]
    shapes: list[tuple[int, WaveShape]]

    def phase_at(self, t: float) -> tuple[float, float, float]:
        for piece in reversed(self.phase):
            if t >= piece.t0:
                return piece.at(t)
        return self.phase[0].at(t)

    def shape_of(self, cycle: int) -> WaveShape:
        for first_cycle, shape in reversed(self.shapes):
            if cycle >= first_cycle:
                return shape
        return _FLAT

    def at(self, t: float) -> tuple[float, float, float]:
        cycles, frequency, frequency_rate = self.phase_at(t)
        cycle = math.floor(cycles)
        phase = cycles - cycle
        shape = self.shape_of(cycle)
        if phase < shape.rise_share:
            start = -self.shape_of(cycle - 1).lower
            end = shape.upper
            share = shape.rise_share
            progress = phase / share
        else:
            start = shape.upper
            end = -shape.lower
            share = 1.0 - shape.rise_share
            progress = (phase - shape.rise_share) / share
        distance = end - start
        angle = math.pi * progress
        sine, cosine = math.sin(angle), math.cos(angle)
        rate = frequency / share
        position = start + distance * (1.0 - cosine) / 2.0
        velocity = distance * (math.pi / 2.0) * sine * rate
        acceleration = distance * (math.pi**2 / 2.0) * cosine * rate * rate + distance * (
            math.pi / 2.0
        ) * sine * (frequency_rate / share)
        return position, velocity, acceleration


@dataclass(frozen=True)
class _WaveStop:
    """The wave part moving smoothly to zero."""

    t_start: float
    curve: Quintic

    def at(self, t: float) -> tuple[float, float, float]:
        return self.curve.at(t)


@dataclass(frozen=True)
class _WaveRest:
    """No wave."""

    t_start: float

    def at(self, t: float) -> tuple[float, float, float]:
        return 0.0, 0.0, 0.0


def _piece_at(pieces: list, starts: str, t: float) -> Any:
    for piece in reversed(pieces):
        if t >= getattr(piece, starts):
            return piece
    return pieces[0]


def _number(value: Any, name: str) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        raise _Refusal(f"{name} must be a number")
    return float(value)


class TrajectoryGenerator:
    """Makes the target motion and applies setting changes without jumps."""

    def __init__(self, config: M4Config, model: ModelParameters, start_time: float = 0.0) -> None:
        self._limits = config.limits
        self._feasibility = config.feasibility
        self._timing = config.trajectory
        self._model = model
        defaults = config.defaults
        self.settings = Settings(
            mode=defaults.mode,
            centre_mm=float(defaults.centre_mm),
            upper_amplitude_mm=float(defaults.upper_amplitude_mm),
            lower_amplitude_mm=float(defaults.lower_amplitude_mm),
            frequency_hz=float(defaults.frequency_hz),
            rise_fall_ratio=float(defaults.rise_fall_ratio),
            top_assist=int(defaults.top_assist),
        )
        if self.settings.mode not in ALL_MODES:
            raise ValueError(f"unknown default mode {self.settings.mode!r}")
        self._centre: list[Quintic] = [Quintic.constant(start_time, self.settings.centre_mm)]
        self._wave: list[_WaveRun | _WaveStop | _WaveRest] = [_WaveRest(start_time)]
        self._assist: list[tuple[float, int]] = [(start_time, self.settings.top_assist)]
        self._sampled_until = start_time
        self._centre_fast_until = start_time
        self._events: list[float] = []
        shape = wave_shape(self.settings)
        if shape is not None:
            refusal = self._check(self.settings, start_time)
            if refusal is not None:
                raise ValueError(f"default settings are not feasible: {refusal}")
            self._start_wave(self.settings, shape, start_time)

    # --- Reading the trajectory ---------------------------------------------------------

    def sample(self, t: float) -> TargetSample:
        """Target at time ``t``. Later changes never alter a moment that was sampled."""
        if t > self._sampled_until:
            self._sampled_until = t
        centre = _piece_at(self._centre, "t0", t).at(t)
        wave = _piece_at(self._wave, "t_start", t).at(t)
        return TargetSample(centre[0] + wave[0], centre[1] + wave[1], centre[2] + wave[2])

    def point(self, t: float) -> PointValues:
        """Target height, bottom feed-forward and top assist level for a target point at ``t``.

        The feed-forward is the extra bottom-blower speed, on top of the hover speed, that
        the model needs for the target's acceleration and velocity. It is taken a little
        ahead in time (by the blower's time constant) so that the blower speed arrives on
        time. The assist level is taken ahead by the top blower's time constant.
        """
        model = self._model
        height = self.sample(t).height
        bottom_time = t + model.tau_bottom_s
        needed = self._needed_speed(bottom_time)
        top_help = model.assist_speed_equivalent(self._assist_level(bottom_time, needed))
        feed_forward = needed - top_help - model.hover_rpm
        lowest = model.bottom_min_rpm - model.hover_rpm
        highest = model.bottom_max_rpm - model.hover_rpm
        feed_forward = min(max(feed_forward, lowest), highest)
        top_time = t + model.tau_top_s
        assist = self._assist_level(top_time, self._needed_speed(top_time))
        return PointValues(height, math.floor(feed_forward + 0.5), assist)

    def phase(self, t: float) -> float | None:
        """Cycles of the wave counted up to ``t`` (whole numbers are troughs), or ``None``."""
        piece = _piece_at(self._wave, "t_start", t)
        return piece.phase_at(t)[0] if isinstance(piece, _WaveRun) else None

    def frequency(self, t: float) -> float | None:
        """Frequency of the wave at ``t`` in Hz, or ``None`` when no wave runs."""
        piece = _piece_at(self._wave, "t_start", t)
        return piece.phase_at(t)[1] if isinstance(piece, _WaveRun) else None

    def event_times(self) -> list[float]:
        """Moments at which a change begins or a transition ends."""
        return sorted(set(self._events))

    @property
    def committed_until(self) -> float:
        """Latest moment handed out so far; changes take effect after it."""
        return self._sampled_until

    def settled_by(self) -> float:
        """Time by which every transition planned so far has ended (troughs not counted)."""
        times = [self._centre[-1].end, self._sampled_until]
        tail = self._wave[-1]
        if isinstance(tail, _WaveStop):
            times.append(tail.curve.end)
        elif isinstance(tail, _WaveRun):
            times.append(tail.t_start)
            last = tail.phase[-1]
            times.append(last.t0 + max(last.ramp_s, 0.0))
        return max(times)

    # --- Changing settings --------------------------------------------------------------

    def request(self, now: float, parameter: str, value: Any) -> Decision:
        """Asks for one setting to change. Refused changes leave everything as it is."""
        try:
            candidate, applied = self._candidate(parameter, value)
        except _Refusal as refusal:
            return Decision(False, None, str(refusal))
        if candidate == self.settings:
            return Decision(True, applied, "")
        effective = max(now, self._sampled_until)
        reason = self._check(candidate, effective)
        if reason is not None:
            return Decision(False, None, reason)
        self._apply(candidate, effective)
        self.settings = candidate
        return Decision(True, applied, "")

    def _candidate(self, parameter: str, value: Any) -> tuple[Settings, Any]:
        settings, limits = self.settings, self._limits
        if parameter == wire.PARAM_MODE:
            if not isinstance(value, str) or value not in ALL_MODES:
                raise _Refusal(f"unknown mode {value!r}; use hold, sine, asymmetric or game")
            return replace(settings, mode=value), value
        if parameter == wire.PARAM_CENTRE:
            number = _number(value, "centre")
            return replace(settings, centre_mm=number), number
        if parameter == wire.PARAM_UPPER_AMPLITUDE:
            number = self._amplitude(value, "upper amplitude")
            return replace(settings, upper_amplitude_mm=number), number
        if parameter == wire.PARAM_LOWER_AMPLITUDE:
            number = self._amplitude(value, "lower amplitude")
            return replace(settings, lower_amplitude_mm=number), number
        if parameter == wire.PARAM_FREQUENCY:
            number = _number(value, "frequency")
            if not limits.frequency_min_hz <= number <= limits.frequency_max_hz:
                raise _Refusal(
                    f"frequency {number:g} Hz is outside the offered range "
                    f"{limits.frequency_min_hz:g} to {limits.frequency_max_hz:g} Hz"
                )
            return replace(settings, frequency_hz=number), number
        if parameter == wire.PARAM_RISE_FALL_RATIO:
            number = _number(value, "rise-to-fall ratio")
            if not limits.rise_fall_ratio_min <= number <= limits.rise_fall_ratio_max:
                raise _Refusal(
                    f"rise-to-fall ratio {number:g} is outside the range "
                    f"{limits.rise_fall_ratio_min:g} to {limits.rise_fall_ratio_max:g}"
                )
            return replace(settings, rise_fall_ratio=number), number
        if parameter == wire.PARAM_TOP_ASSIST:
            number = _number(value, "top-blower assist")
            if not 0.0 <= number <= 1000.0:
                raise _Refusal(f"top-blower assist {number:g} is outside the range 0 to 1000")
            assist = math.floor(number + 0.5)
            return replace(settings, top_assist=assist), assist
        raise _Refusal(f"unknown parameter {parameter!r}")

    def _amplitude(self, value: Any, name: str) -> float:
        number = _number(value, name)
        if number < 0.0:
            raise _Refusal(f"{name} must not be negative")
        span = self._limits.usable_max_mm - self._limits.usable_min_mm
        if number > span:
            raise _Refusal(f"{name} {number:g} mm is larger than the usable range of {span:g} mm")
        return number

    def _check(self, candidate: Settings, effective: float) -> str | None:
        """Returns the reason why the candidate settings cannot be followed, or ``None``."""
        limits = self._limits
        if not limits.usable_min_mm <= candidate.centre_mm <= limits.usable_max_mm:
            return (
                f"centre {candidate.centre_mm:g} mm is outside the usable range "
                f"{limits.usable_min_mm:g} to {limits.usable_max_mm:g} mm"
            )
        shape = wave_shape(candidate)
        if shape is None:
            return None

        # Shapes that are active from the effective moment on, in the order they occur.
        sequence: list[WaveShape] = []
        frequency = candidate.frequency_hz
        tail = self._wave[-1]
        if isinstance(tail, _WaveRun) and tail.t_start <= effective:
            cycles, frequency_now, _ = tail.phase_at(effective)
            frequency = max(frequency, frequency_now)
            current = math.floor(cycles)
            sequence.append(tail.shape_of(current))
            sequence.extend(shape_ for first, shape_ in tail.shapes if first > current)
        if not sequence or sequence[-1] != shape:
            sequence.append(shape)

        centre_now = _piece_at(self._centre, "t0", effective).at(effective)[0]
        centre_low = min(centre_now, self._centre[-1].end_value, candidate.centre_mm)
        centre_high = max(centre_now, self._centre[-1].end_value, candidate.centre_mm)
        window = speed_window(self._model, self._feasibility.steady_share, candidate.top_assist)

        previous: WaveShape | None = None
        for item in sequence:
            peak = centre_high + item.upper
            trough = centre_low - item.lower
            if peak > limits.usable_max_mm:
                return (
                    f"peak {peak:g} mm (centre {centre_high:g} mm + upper amplitude "
                    f"{item.upper:g} mm) is above the usable maximum {limits.usable_max_mm:g} mm"
                )
            if trough < limits.usable_min_mm:
                return (
                    f"trough {trough:g} mm (centre {centre_low:g} mm - lower amplitude "
                    f"{item.lower:g} mm) is below the usable minimum {limits.usable_min_mm:g} mm"
                )
            height = item.upper + item.lower
            rise_rate = frequency / item.rise_share
            fall_rate = frequency / (1.0 - item.rise_share)
            moves = [("the rise", height, rise_rate), ("the fall", -height, fall_rate)]
            if previous is not None and previous.lower + item.upper > height:
                moves.append(
                    ("the first rise after the change", previous.lower + item.upper, rise_rate)
                )
            for label, distance, rate in moves:
                violation = check_half_cosine(self._model, window, distance, rate)
                if violation is not None:
                    return violation.describe(f"{label} at {frequency:g} Hz")
            previous = item
        return None

    def _apply(self, candidate: Settings, effective: float) -> None:
        old = self.settings
        self._events.append(effective)
        tail = self._wave[-1]

        if candidate.frequency_hz != old.frequency_hz and isinstance(tail, _WaveRun):
            new_frequency = candidate.frequency_hz
            if tail.t_start > effective:
                tail.phase[:] = [_PhasePiece(tail.t_start, 0.0, new_frequency, new_frequency, 0.0)]
            else:
                cycles, frequency_now, _ = tail.phase_at(effective)
                ramp = self._frequency_ramp(tail, cycles, frequency_now, new_frequency)
                tail.phase.append(
                    _PhasePiece(effective, cycles, frequency_now, new_frequency, ramp)
                )
                self._events.append(effective + ramp)

        old_shape, new_shape = wave_shape(old), wave_shape(candidate)
        if new_shape != old_shape:
            if isinstance(tail, _WaveRun):
                started = tail.t_start <= effective
                if new_shape is None:
                    if started:
                        self._stop_wave(tail, effective)
                    else:
                        self._wave.pop()
                elif started:
                    first_cycle = math.ceil(tail.phase_at(effective)[0] - 1e-9)
                    tail.shapes[:] = [entry for entry in tail.shapes if entry[0] < first_cycle]
                    tail.shapes.append((first_cycle, new_shape))
                else:
                    tail.shapes[:] = [(0, new_shape)]
            elif new_shape is not None:
                self._start_wave(candidate, new_shape, effective)

        if candidate.centre_mm != old.centre_mm:
            self._move_centre(candidate.centre_mm, effective)

        if candidate.top_assist != old.top_assist:
            self._assist.append((effective, candidate.top_assist))

    # --- Planning the transitions -------------------------------------------------------

    def _start_wave(self, settings: Settings, shape: WaveShape, effective: float) -> None:
        tail = self._wave[-1]
        at_rest_from = tail.curve.end if isinstance(tail, _WaveStop) else tail.t_start
        start = max(effective, at_rest_from, self._centre_fast_until)
        frequency = settings.frequency_hz
        self._wave.append(
            _WaveRun(start, [_PhasePiece(start, 0.0, frequency, frequency, 0.0)], [(0, shape)])
        )
        self._events.append(start)

    def _stop_wave(self, run: _WaveRun, effective: float) -> None:
        position, velocity, acceleration = run.at(effective)
        share = 1.0 - self._feasibility.centre_step_share
        window = speed_window(self._model, share)
        duration = self._timing.wave_stop_min_s
        while True:
            curve = Quintic.to_rest(effective, duration, position, velocity, acceleration, 0.0)
            motion = polynomial_motion(curve.coefficients, duration)
            if check_motion(self._model, window, *motion) is None or duration > _LONGEST_STEP_S:
                break
            duration *= _STRETCH
        self._wave.append(_WaveStop(effective, curve))
        self._events.append(curve.end)

    def _frequency_ramp(
        self, run: _WaveRun, cycles: float, frequency_now: float, frequency_new: float
    ) -> float:
        """Duration of a frequency change, long enough to keep its extra motion small."""
        current = math.floor(cycles)
        shapes = [run.shape_of(current - 1), run.shape_of(current)]
        shapes.extend(shape for first, shape in run.shapes if first > current)
        worst = 0.0
        for before, after in zip(shapes, shapes[1:], strict=False):
            height = max(after.upper + after.lower, before.lower + after.upper)
            worst = max(worst, height / min(after.rise_share, 1.0 - after.rise_share))
        _, acceleration_limit = gentle_limits(self._model, self._feasibility.frequency_ramp_share)
        needed = 1.5 * abs(frequency_new - frequency_now) * worst * (math.pi / 2.0)
        return max(self._timing.frequency_ramp_min_s, needed / acceleration_limit)

    def _move_centre(self, target: float, effective: float) -> None:
        position, velocity, acceleration = _piece_at(self._centre, "t0", effective).at(effective)
        tail = self._wave[-1]
        wave_busy = isinstance(tail, _WaveRun) or (
            isinstance(tail, _WaveStop) and tail.curve.end > effective
        )
        velocity_limit, acceleration_limit = gentle_limits(
            self._model, self._feasibility.centre_step_share
        )
        gentle = wave_busy and abs(velocity) <= velocity_limit
        gentle = gentle and abs(acceleration) <= acceleration_limit
        distance = abs(target - position)
        duration = self._timing.centre_step_min_s
        if gentle:
            duration = max(
                duration,
                1.875 * distance / velocity_limit,
                math.sqrt(5.7735 * distance / acceleration_limit),
            )
        window = speed_window(self._model, self._feasibility.steady_share)
        while True:
            curve = Quintic.to_rest(effective, duration, position, velocity, acceleration, target)
            speeds, accelerations = polynomial_motion(curve.coefficients, duration)
            if gentle:
                fits = (
                    abs(speeds).max() <= velocity_limit * 1.0001
                    and abs(accelerations).max() <= acceleration_limit * 1.0001
                )
            else:
                fits = check_motion(self._model, window, speeds, accelerations) is None
            if fits or duration > _LONGEST_STEP_S:
                break
            duration *= _STRETCH
        self._centre.append(curve)
        self._events.append(curve.end)
        if not gentle:
            # A quick step uses the range a wave would need, so a wave waits for its end.
            self._centre_fast_until = curve.end
            if isinstance(tail, _WaveRun) and tail.t_start > effective:
                delayed = max(tail.t_start, curve.end)
                first = tail.phase[0]
                tail.phase[0] = replace(first, t0=delayed)
                tail.t_start = delayed
                self._events.append(delayed)

    # --- Feed-forward -------------------------------------------------------------------

    def _needed_speed(self, t: float) -> float:
        sample = self.sample(t)
        return required_speed(self._model, sample.acceleration, sample.velocity)

    def _assist_setting(self, t: float) -> int:
        for start, setting in reversed(self._assist):
            if t >= start:
                return setting
        return self._assist[0][1]

    def _assist_level(self, t: float, needed_rpm: float) -> int:
        """Top-blower assist level for the moment ``t``, scaled by the assist setting."""
        setting = self._assist_setting(t)
        shortfall = needed_rpm - self._model.bottom_max_rpm
        if setting <= 0 or shortfall <= 0.0:
            return 0
        needed_level = 3
        for level in (1, 2, 3):
            if self._model.assist_speed_equivalent(level) >= shortfall:
                needed_level = level
                break
        scaled = math.floor(needed_level * setting / 1000.0 + 0.5)
        return min(scaled, max_assist_level(setting))

    # --- Housekeeping -------------------------------------------------------------------

    def prune(self, before: float) -> None:
        """Forgets everything that only matters for moments earlier than ``before``."""
        self._centre = _keep_from(self._centre, "t0", before)
        self._wave = _keep_from(self._wave, "t_start", before)
        while len(self._assist) > 1 and self._assist[1][0] <= before:
            self._assist.pop(0)
        self._events = [moment for moment in self._events if moment >= before]
        for piece in self._wave:
            if isinstance(piece, _WaveRun) and piece.t_start <= before:
                piece.phase[:] = _keep_from(piece.phase, "t0", before)
                keep_from_cycle = math.floor(piece.phase_at(before)[0]) - 1
                while len(piece.shapes) > 1 and piece.shapes[1][0] <= keep_from_cycle:
                    piece.shapes.pop(0)


def _keep_from(pieces: list, starts: str, before: float) -> list:
    index = 0
    for position, piece in enumerate(pieces):
        if getattr(piece, starts) <= before:
            index = position
    return pieces[index:]

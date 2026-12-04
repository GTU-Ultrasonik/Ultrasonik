"""R4.1: hold, sine and asymmetric targets match their closed-form formulas within 0.1 mm."""

from __future__ import annotations

import matplotlib.pyplot as plt
import numpy as np
import pytest
from helpers import (
    asymmetric_formula,
    sample_run,
    sine_formula,
    smooth_step_formula,
    time_of_phase,
)

from ultrasonik_m4 import wire
from ultrasonik_m4.model import BUILTIN_PARAMETERS
from ultrasonik_m4.trajectory import TrajectoryGenerator

LIMIT_MM = 0.1
_worst: dict[str, float] = {}
_curves: dict[str, tuple[np.ndarray, np.ndarray, np.ndarray]] = {}


def through_the_wire(generator: TrajectoryGenerator, times_ms: np.ndarray) -> np.ndarray:
    """Target heights as a receiver decodes them from ``target_points`` messages."""
    heights = []
    for begin in range(0, len(times_ms), 11):
        chunk = times_ms[begin : begin + 11]
        points = []
        for t_ms in chunk:
            values = generator.point(int(t_ms) / 1000.0)
            points.append(
                wire.TargetPoint(
                    int(t_ms), values.height_mm, values.feed_forward_rpm, values.assist_level
                )
            )
        datagram = wire.encode_target_points(1, int(chunk[0]), points)
        decoded = wire.target_points_from(wire.parse(datagram))
        heights.extend(point.height_mm for point in decoded.points)
    return np.asarray(heights)


def test_hold_is_constant_and_steps_smoothly(config):
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    times, heights, _, _ = sample_run(generator, 0.0, 3.0)
    deviation = float(np.max(np.abs(heights - config.defaults.centre_mm)))

    assert generator.request(3.0, wire.PARAM_CENTRE, 720.0).accepted
    start, end = generator.event_times()[-2:]
    times_ms = np.arange(2900, int(end * 1000) + 1500, 7)
    decoded = through_the_wire(generator, times_ms)
    expected = smooth_step_formula(times_ms / 1000.0, start, end - start, 500.0, 720.0)
    deviation = max(deviation, float(np.max(np.abs(decoded - expected))))

    _worst["hold"] = deviation
    _curves["hold"] = (times_ms / 1000.0, decoded, expected)
    assert deviation <= LIMIT_MM


@pytest.mark.parametrize(
    ("centre", "amplitude", "frequency"),
    [(500.0, 150.0, 0.1), (300.0, 80.0, 0.35), (640.0, 240.0, 0.2), (420.0, 12.5, 0.5)],
)
def test_sine_matches_formula(config, centre, amplitude, frequency):
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    for parameter, value in (
        (wire.PARAM_CENTRE, centre),
        (wire.PARAM_UPPER_AMPLITUDE, amplitude),
        (wire.PARAM_FREQUENCY, frequency),
        (wire.PARAM_MODE, wire.MODE_SINE),
    ):
        assert generator.request(0.0, parameter, value).accepted
    begin = generator.settled_by()
    period = 1.0 / frequency
    # The first cycle starts from the centre; from the first trough on the wave is steady.
    trough = time_of_phase(generator, 1.0, begin, begin + 2.0 * period)
    times_ms = np.arange(int(trough * 1000) + 1, int((trough + 3.0 * period) * 1000), 3)
    decoded = through_the_wire(generator, times_ms)
    expected = sine_formula(times_ms / 1000.0, centre, amplitude, frequency, trough)
    deviation = float(np.max(np.abs(decoded - expected)))
    _worst["sine"] = max(_worst.get("sine", 0.0), deviation)
    if "sine" not in _curves:
        _curves["sine"] = (times_ms / 1000.0, decoded, expected)
    assert deviation <= LIMIT_MM


@pytest.mark.parametrize(
    ("centre", "upper", "lower", "frequency", "ratio"),
    [
        (500.0, 120.0, 60.0, 0.2, 0.5),
        (600.0, 50.0, 150.0, 0.1, 2.0),
        (450.0, 200.0, 200.0, 0.15, 0.3),
        (520.0, 90.0, 30.0, 0.4, 1.0),
    ],
)
def test_asymmetric_wave_matches_formula(config, centre, upper, lower, frequency, ratio):
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    for parameter, value in (
        (wire.PARAM_CENTRE, centre),
        (wire.PARAM_UPPER_AMPLITUDE, upper),
        (wire.PARAM_LOWER_AMPLITUDE, lower),
        (wire.PARAM_FREQUENCY, frequency),
        (wire.PARAM_RISE_FALL_RATIO, ratio),
        (wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
    ):
        decision = generator.request(0.0, parameter, value)
        assert decision.accepted, decision.reason
    begin = generator.settled_by()
    period = 1.0 / frequency
    trough = time_of_phase(generator, 1.0, begin, begin + 2.0 * period)
    times_ms = np.arange(int(trough * 1000) + 1, int((trough + 3.0 * period) * 1000), 3)
    decoded = through_the_wire(generator, times_ms)
    expected = asymmetric_formula(times_ms / 1000.0, centre, upper, lower, frequency, ratio, trough)
    deviation = float(np.max(np.abs(decoded - expected)))
    _worst["asymmetric"] = max(_worst.get("asymmetric", 0.0), deviation)
    if "asymmetric" not in _curves:
        _curves["asymmetric"] = (times_ms / 1000.0, decoded, expected)
    assert deviation <= LIMIT_MM


def test_record_r4_01(requirement_log, plot_dir):
    assert set(_worst) == {"hold", "sine", "asymmetric"}, "the formula tests did not all run"
    figure, axes = plt.subplots(1, 3, figsize=(13, 3.6))
    titles = {
        "hold": "Hold: smooth step",
        "sine": "Sine wave",
        "asymmetric": "Asymmetric wave",
    }
    for axis, name in zip(axes, ("hold", "sine", "asymmetric"), strict=True):
        times, decoded, expected = _curves[name]
        axis.plot(times, expected, color="0.6", linewidth=4, label="formula")
        axis.plot(times, decoded, color="tab:blue", linewidth=1, label="targets sent")
        axis.set_title(f"{titles[name]} (max. deviation {_worst[name]:.4f} mm)", fontsize=9)
        axis.set_xlabel("time (s)")
        axis.set_ylabel("target height (mm)")
        axis.grid(alpha=0.3)
    axes[0].legend(fontsize=8)
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_01_formulas.png", dpi=110)
    plt.close(figure)

    worst = max(_worst.values())
    requirement_log.record(
        "R4.1",
        "Targets decoded from target_points messages against the closed-form formulas "
        "(hold step, 4 sine and 4 asymmetric settings)",
        f"largest deviation <= {LIMIT_MM} mm",
        f"{worst:.4f} mm (hold {_worst['hold']:.4f}, sine {_worst['sine']:.4f}, "
        f"asymmetric {_worst['asymmetric']:.4f})",
        worst <= LIMIT_MM,
        plot="r4_01_formulas.png",
    )

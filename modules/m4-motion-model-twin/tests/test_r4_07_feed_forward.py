"""R4.7: feed-forward reduces the tracking error of a wave on the model.

The same wave is flown twice in the closed-loop simulation: once with the feed-forward of
the target points added to the controller output and once without it. Everything else
(controller gains, plant, noise) is identical. The trajectory generator uses the fitted
model; the simulated plant uses the known coefficients, so the two differ slightly, as
they will on the rig.
"""

from __future__ import annotations

from dataclasses import replace

import matplotlib.pyplot as plt
import pytest

from ultrasonik_m4 import wire
from ultrasonik_m4.simulation import Change, SimulationResult, simulate_closed_loop
from ultrasonik_m4.synthetic import SYNTHETIC_RIG

DURATION_S = 60.0
SETTLE_S = 15.0

WAVES = {
    "sine 0.3 Hz, amplitude 100 mm": [
        Change(0.0, wire.PARAM_FREQUENCY, 0.3),
        Change(0.0, wire.PARAM_MODE, wire.MODE_SINE),
    ],
    "sine 0.5 Hz, amplitude 60 mm": [
        Change(0.0, wire.PARAM_UPPER_AMPLITUDE, 60.0),
        Change(0.0, wire.PARAM_FREQUENCY, 0.5),
        Change(0.0, wire.PARAM_MODE, wire.MODE_SINE),
    ],
    "asymmetric 0.25 Hz, rise-to-fall ratio 0.4": [
        Change(0.0, wire.PARAM_FREQUENCY, 0.25),
        Change(0.0, wire.PARAM_RISE_FALL_RATIO, 0.4),
        Change(0.0, wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
    ],
}
_results: dict[str, tuple[float, float]] = {}
_traces: dict[str, tuple[SimulationResult, SimulationResult]] = {}


def fly(config, model, changes, use_feed_forward: bool) -> SimulationResult:
    result = simulate_closed_loop(
        config,
        generator_model=model,
        plant_model=SYNTHETIC_RIG,
        duration_s=DURATION_S,
        changes=changes,
        use_feed_forward=use_feed_forward,
        noise_mm=1.0,
        seed=7,
    )
    assert not result.refused, result.refused
    return result


@pytest.mark.parametrize("name", list(WAVES))
def test_feed_forward_lowers_the_tracking_error(config, synthetic, name):
    with_ff = fly(config, synthetic.fit.parameters, WAVES[name], True)
    without_ff = fly(config, synthetic.fit.parameters, WAVES[name], False)
    error_with = with_ff.tracking_error_rms(SETTLE_S)
    error_without = without_ff.tracking_error_rms(SETTLE_S)
    _results[name] = (error_with, error_without)
    _traces[name] = (with_ff, without_ff)
    assert error_with < error_without


def test_feed_forward_helps_with_a_model_that_is_off(config, synthetic):
    """The benefit does not depend on a perfect model: coefficients 15 % off still help."""
    fitted = synthetic.fit.parameters
    off = replace(
        fitted,
        terminal_velocity_mm_s=fitted.terminal_velocity_mm_s * 1.15,
        tau_bottom_s=fitted.tau_bottom_s * 0.85,
    )
    changes = WAVES["sine 0.3 Hz, amplitude 100 mm"]
    error_with = fly(config, off, changes, True).tracking_error_rms(SETTLE_S)
    error_without = fly(config, off, changes, False).tracking_error_rms(SETTLE_S)
    assert error_with < error_without


def test_feed_forward_is_extra_speed_on_top_of_hover(config, synthetic):
    """In a steady hold the feed-forward is zero: the hover speed is never sent twice."""
    result = simulate_closed_loop(
        config, synthetic.fit.parameters, SYNTHETIC_RIG, duration_s=5.0, use_feed_forward=True
    )
    assert abs(result.feed_forward_rpm).max() == 0.0
    assert (result.assist_level == 0).all()


def test_record_r4_07(requirement_log, plot_dir):
    assert set(_results) == set(WAVES), "the feed-forward tests did not all run"
    name = "asymmetric 0.25 Hz, rise-to-fall ratio 0.4"
    with_ff, without_ff = _traces[name]
    shown = (with_ff.time_s >= SETTLE_S) & (with_ff.time_s <= SETTLE_S + 16.0)
    figure, (upper, lower) = plt.subplots(2, 1, figsize=(9, 5.4), sharex=True)
    upper.plot(with_ff.time_s[shown], with_ff.target_mm[shown], color="0.5", label="target")
    upper.plot(
        without_ff.time_s[shown],
        without_ff.height_mm[shown],
        color="tab:red",
        linewidth=1,
        label="ball without feed-forward",
    )
    upper.plot(
        with_ff.time_s[shown],
        with_ff.height_mm[shown],
        color="tab:blue",
        linewidth=1,
        label="ball with feed-forward",
    )
    upper.set_ylabel("height (mm)")
    upper.set_title(f"Closed-loop simulation: {name}", fontsize=10)
    upper.legend(fontsize=8, loc="upper right")
    lower.plot(
        without_ff.time_s[shown],
        (without_ff.height_mm - without_ff.target_mm)[shown],
        color="tab:red",
        linewidth=1,
        label=f"without: {_results[name][1]:.1f} mm RMS",
    )
    lower.plot(
        with_ff.time_s[shown],
        (with_ff.height_mm - with_ff.target_mm)[shown],
        color="tab:blue",
        linewidth=1,
        label=f"with: {_results[name][0]:.1f} mm RMS",
    )
    lower.set_ylabel("tracking error (mm)")
    lower.set_xlabel("time (s)")
    lower.legend(fontsize=8, loc="upper right")
    for axis in (upper, lower):
        axis.grid(alpha=0.3)
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_07_feed_forward.png", dpi=110)
    plt.close(figure)

    measured = "; ".join(
        f"{wave}: {with_error:.1f} mm with, {without_error:.1f} mm without"
        for wave, (with_error, without_error) in _results.items()
    )
    requirement_log.record(
        "R4.7",
        f"{len(_results)} waves flown on the model for {DURATION_S:g} s each, with and without "
        "feed-forward (same controller, plant and noise)",
        "RMS tracking error lower with feed-forward for every wave",
        measured,
        all(with_error < without_error for with_error, without_error in _results.values()),
        plot="r4_07_feed_forward.png",
    )

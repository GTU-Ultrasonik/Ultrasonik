"""R4.2: changing a setting during a run adds no step to the target and no step in velocity;
a frequency change keeps the phase.

Every scenario brings the generator into a running state, changes one setting and then
samples the target every millisecond until the change has fully taken effect.

Measured per scenario:

- added step:    largest |h(t + 1 ms) - h(t) - v(t) * 1 ms|, the part of a position change
                 that the normal motion does not explain (limit 2 mm);
- velocity step: largest velocity change within 1 ms beyond what the acceleration explains,
                 and the largest difference of the velocity just before and just after every
                 moment at which a change begins or ends (limit 0.1 mm/s);
- phase jump:    for frequency changes, the difference of the wave's phase just before and
                 just after the change (limit 0.000001 cycles).
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

import matplotlib.pyplot as plt
import numpy as np
import pytest
from helpers import sample_run, sine_formula, time_of_phase

from ultrasonik_m4 import wire
from ultrasonik_m4.model import BUILTIN_PARAMETERS
from ultrasonik_m4.trajectory import TrajectoryGenerator

STEP_LIMIT_MM = 2.0
VELOCITY_STEP_LIMIT_MM_S = 0.1
PHASE_LIMIT_CYCLES = 1e-6
DT = 0.001
EPSILON = 1e-6


@dataclass
class Scenario:
    name: str
    setup: list[tuple[str, Any]]
    changes: list[tuple[float, str, Any]]  # (seconds after the run-in, parameter, value)
    run_in_s: float = 12.0
    observe_s: float = 26.0
    frequency_change: bool = False
    results: dict[str, float] = field(default_factory=dict)


SINE = [(wire.PARAM_FREQUENCY, 0.2), (wire.PARAM_MODE, wire.MODE_SINE)]
ASYMMETRIC = [
    (wire.PARAM_FREQUENCY, 0.2),
    (wire.PARAM_RISE_FALL_RATIO, 0.6),
    (wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
]

SCENARIOS = [
    Scenario("hold: centre 500 -> 700 mm", [], [(0.0, wire.PARAM_CENTRE, 700.0)]),
    Scenario(
        "hold: centre changed again during the step",
        [],
        [(0.0, wire.PARAM_CENTRE, 800.0), (0.4, wire.PARAM_CENTRE, 300.0)],
    ),
    Scenario("sine: centre 500 -> 600 mm", SINE, [(0.3, wire.PARAM_CENTRE, 600.0)]),
    Scenario("sine: amplitude 100 -> 160 mm", SINE, [(1.3, wire.PARAM_UPPER_AMPLITUDE, 160.0)]),
    Scenario("sine: amplitude 100 -> 20 mm", SINE, [(2.1, wire.PARAM_UPPER_AMPLITUDE, 20.0)]),
    Scenario(
        "sine: frequency 0.2 -> 0.35 Hz",
        SINE,
        [(1.7, wire.PARAM_FREQUENCY, 0.35)],
        frequency_change=True,
    ),
    Scenario(
        "sine: frequency 0.2 -> 0.05 Hz",
        SINE,
        [(0.9, wire.PARAM_FREQUENCY, 0.05)],
        observe_s=45.0,
        frequency_change=True,
    ),
    Scenario(
        "sine: frequency changed twice within 0.2 s",
        SINE,
        [(0.5, wire.PARAM_FREQUENCY, 0.4), (0.7, wire.PARAM_FREQUENCY, 0.1)],
        frequency_change=True,
    ),
    Scenario(
        "asymmetric: upper amplitude 100 -> 150 mm",
        ASYMMETRIC,
        [(0.6, wire.PARAM_UPPER_AMPLITUDE, 150.0)],
    ),
    Scenario(
        "asymmetric: lower amplitude 100 -> 40 mm",
        ASYMMETRIC,
        [(2.2, wire.PARAM_LOWER_AMPLITUDE, 40.0)],
    ),
    Scenario(
        "asymmetric: rise-to-fall ratio 0.6 -> 0.3",
        ASYMMETRIC,
        [(1.1, wire.PARAM_RISE_FALL_RATIO, 0.3)],
    ),
    Scenario(
        "asymmetric: frequency 0.2 -> 0.3 Hz",
        ASYMMETRIC,
        [(3.3, wire.PARAM_FREQUENCY, 0.3)],
        frequency_change=True,
    ),
    Scenario(
        "asymmetric: top-blower assist 0 -> 1000",
        ASYMMETRIC,
        [(0.8, wire.PARAM_TOP_ASSIST, 1000)],
    ),
    Scenario("mode: sine -> asymmetric", SINE, [(1.9, wire.PARAM_MODE, wire.MODE_ASYMMETRIC)]),
    Scenario("mode: asymmetric -> sine", ASYMMETRIC, [(0.2, wire.PARAM_MODE, wire.MODE_SINE)]),
    Scenario("mode: sine -> hold", SINE, [(1.4, wire.PARAM_MODE, wire.MODE_HOLD)]),
    Scenario("mode: asymmetric -> hold", ASYMMETRIC, [(2.9, wire.PARAM_MODE, wire.MODE_HOLD)]),
    Scenario("mode: sine -> game", SINE, [(0.7, wire.PARAM_MODE, wire.MODE_GAME)]),
    Scenario("mode: hold -> sine", [], [(0.0, wire.PARAM_MODE, wire.MODE_SINE)]),
    Scenario("mode: hold -> asymmetric", [], [(0.0, wire.PARAM_MODE, wire.MODE_ASYMMETRIC)]),
    Scenario(
        "mode: hold -> sine while the centre moves",
        [],
        [(0.0, wire.PARAM_CENTRE, 650.0), (0.3, wire.PARAM_MODE, wire.MODE_SINE)],
    ),
]

_done: list[Scenario] = []


def run_scenario(config, scenario: Scenario):
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    for parameter, value in scenario.setup:
        decision = generator.request(0.0, parameter, value)
        assert decision.accepted, decision.reason

    before = sample_run(generator, 0.0, scenario.run_in_s, DT)
    pieces = [before]
    clock = scenario.run_in_s
    phase_jump = 0.0
    for offset, parameter, value in scenario.changes:
        moment = scenario.run_in_s + offset
        if moment > clock:
            pieces.append(sample_run(generator, clock, moment, DT))
            clock = moment
        decision = generator.request(moment, parameter, value)
        assert decision.accepted, decision.reason
        if parameter == wire.PARAM_FREQUENCY:
            effective = generator.event_times()[-2]
            phase_before = generator.phase(effective - EPSILON)
            phase_after = generator.phase(effective + EPSILON)
            rate = generator.frequency(effective) or 0.0
            assert phase_before is not None and phase_after is not None
            jump = abs((phase_after - phase_before) - 2.0 * EPSILON * rate)
            phase_jump = max(phase_jump, jump)
    pieces.append(sample_run(generator, clock, scenario.run_in_s + scenario.observe_s, DT))

    times = np.concatenate([piece[0] for piece in pieces])
    heights = np.concatenate([piece[1] for piece in pieces])
    velocities = np.concatenate([piece[2] for piece in pieces])
    accelerations = np.concatenate([piece[3] for piece in pieces])
    steps = np.diff(times)

    added_step = float(np.max(np.abs(np.diff(heights) - velocities[:-1] * steps)))
    explained = np.maximum(np.abs(accelerations[:-1]), np.abs(accelerations[1:])) * steps
    velocity_step = float(np.max(np.abs(np.diff(velocities)) - 1.05 * explained))
    velocity_step = max(velocity_step, 0.0)
    largest_acceleration = float(np.max(np.abs(accelerations)))
    for moment in generator.event_times():
        left = generator.sample(moment - EPSILON).velocity
        right = generator.sample(moment + EPSILON).velocity
        beyond = abs(right - left) - 2.0 * EPSILON * largest_acceleration * 1.05
        velocity_step = max(velocity_step, beyond)

    scenario.results = {
        "added_step_mm": added_step,
        "velocity_step_mm_s": velocity_step,
        "phase_jump_cycles": phase_jump,
    }
    return generator, times, heights, velocities


@pytest.mark.parametrize("scenario", SCENARIOS, ids=[scenario.name for scenario in SCENARIOS])
def test_setting_change_adds_no_step(config, scenario, plot_dir):
    generator, times, heights, velocities = run_scenario(config, scenario)
    _done.append(scenario)

    if scenario.name == "sine: frequency 0.2 -> 0.35 Hz":
        # After the change the wave is the formula at the new frequency, with the phase it had.
        ramp_end = generator.event_times()[-1]
        cycles = np.ceil(generator.phase(ramp_end))
        trough = time_of_phase(generator, float(cycles), ramp_end, ramp_end + 3.0)
        late = times > trough
        assert late.sum() > 5000
        expected = sine_formula(times[late], 500.0, 100.0, 0.35, trough)
        assert np.max(np.abs(heights[late] - expected)) <= 0.1

        change_at = scenario.run_in_s + scenario.changes[0][0]
        shown = (times > change_at - 6.0) & (times < change_at + 9.0)
        figure, (upper, lower) = plt.subplots(2, 1, figsize=(9, 5), sharex=True)
        upper.plot(times[shown], heights[shown], color="tab:blue")
        upper.axvline(change_at, color="tab:red", linestyle="--", linewidth=1)
        upper.set_ylabel("target height (mm)")
        upper.set_title("Frequency changed from 0.2 Hz to 0.35 Hz during a sine wave", fontsize=10)
        lower.plot(times[shown], velocities[shown], color="tab:green")
        lower.axvline(change_at, color="tab:red", linestyle="--", linewidth=1)
        lower.set_ylabel("target velocity (mm/s)")
        lower.set_xlabel("time (s)")
        for axis in (upper, lower):
            axis.grid(alpha=0.3)
        figure.tight_layout()
        figure.savefig(plot_dir / "r4_02_frequency_change.png", dpi=110)
        plt.close(figure)

    results = scenario.results
    assert results["added_step_mm"] <= STEP_LIMIT_MM
    assert results["velocity_step_mm_s"] <= VELOCITY_STEP_LIMIT_MM_S
    if scenario.frequency_change:
        assert results["phase_jump_cycles"] <= PHASE_LIMIT_CYCLES


def test_targets_already_sent_are_never_rewritten(config):
    """A change takes effect only after the last moment that was already handed out."""
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    for parameter, value in SINE:
        assert generator.request(0.0, parameter, value).accepted
    times = np.arange(0.0, 8.2, 0.004)
    first = np.array([generator.sample(float(t)).height for t in times])
    for parameter, value in (
        (wire.PARAM_FREQUENCY, 0.4),
        (wire.PARAM_UPPER_AMPLITUDE, 30.0),
        (wire.PARAM_CENTRE, 620.0),
        (wire.PARAM_MODE, wire.MODE_HOLD),
    ):
        assert generator.request(8.0, parameter, value).accepted
    again = np.array([generator.sample(float(t)).height for t in times])
    assert np.array_equal(first, again)


def test_record_r4_02(requirement_log):
    assert len(_done) == len(SCENARIOS), "the scenario tests did not all run"
    added = max(scenario.results["added_step_mm"] for scenario in _done)
    velocity = max(scenario.results["velocity_step_mm_s"] for scenario in _done)
    phase = max(scenario.results["phase_jump_cycles"] for scenario in _done)
    passed = (
        added <= STEP_LIMIT_MM
        and velocity <= VELOCITY_STEP_LIMIT_MM_S
        and phase <= PHASE_LIMIT_CYCLES
    )
    requirement_log.record(
        "R4.2",
        f"{len(_done)} setting changes during a run (every setting, every mode change), "
        "target sampled every millisecond",
        f"added step <= {STEP_LIMIT_MM:g} mm; velocity step <= {VELOCITY_STEP_LIMIT_MM_S:g} mm/s; "
        f"phase jump on frequency change <= {PHASE_LIMIT_CYCLES:g} cycles",
        f"added step {added:.4f} mm; velocity step {velocity:.4f} mm/s; "
        f"phase jump {phase:.1e} cycles",
        passed,
        plot="r4_02_frequency_change.png",
    )

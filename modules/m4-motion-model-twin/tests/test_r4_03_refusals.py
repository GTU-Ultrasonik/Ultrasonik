"""R4.3: settings the ball cannot follow are refused with a reason; the current shape continues.

Twenty impossible settings are requested while a wave runs. For each one the test checks
that it is refused, that the refusal carries a reason, and that the target afterwards is
exactly the target of an identical generator that never received the request.
"""

from __future__ import annotations

import math
import threading
import time
from typing import Any

import numpy as np
import pytest
from helpers import free_udp_port

from ultrasonik_m4 import wire
from ultrasonik_m4.model import BUILTIN_PARAMETERS
from ultrasonik_m4.programs import TrajectoryProgram
from ultrasonik_m4.standins import CommandSender, UdpRecorder
from ultrasonik_m4.trajectory import TrajectoryGenerator

# Running state before every request: sine wave, centre 500 mm, amplitude 100 mm, 0.2 Hz.
SINE_SETUP = [(wire.PARAM_FREQUENCY, 0.2), (wire.PARAM_MODE, wire.MODE_SINE)]
# Running state for the fast cases: asymmetric wave at the highest offered frequency.
FAST_SETUP = [
    (wire.PARAM_FREQUENCY, 0.5),
    (wire.PARAM_RISE_FALL_RATIO, 1.0),
    (wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
]

# (setup, parameter, value, words expected in the reason)
IMPOSSIBLE: list[tuple[list, str, Any, str]] = [
    (SINE_SETUP, wire.PARAM_CENTRE, 990.0, "outside the usable range"),
    (SINE_SETUP, wire.PARAM_CENTRE, 10.0, "outside the usable range"),
    (SINE_SETUP, wire.PARAM_CENTRE, 900.0, "above the usable maximum"),
    (SINE_SETUP, wire.PARAM_CENTRE, 120.0, "below the usable minimum"),
    (SINE_SETUP, wire.PARAM_CENTRE, "high", "must be a number"),
    (SINE_SETUP, wire.PARAM_UPPER_AMPLITUDE, 460.0, "above the usable maximum"),
    (SINE_SETUP, wire.PARAM_UPPER_AMPLITUDE, -5.0, "must not be negative"),
    (SINE_SETUP, wire.PARAM_UPPER_AMPLITUDE, 2000.0, "larger than the usable range"),
    (SINE_SETUP, wire.PARAM_FREQUENCY, 0.8, "outside the offered range"),
    (SINE_SETUP, wire.PARAM_FREQUENCY, 0.0, "outside the offered range"),
    (SINE_SETUP, wire.PARAM_FREQUENCY, -0.2, "outside the offered range"),
    (SINE_SETUP, wire.PARAM_MODE, "square", "unknown mode"),
    (SINE_SETUP, wire.PARAM_RISE_FALL_RATIO, 0.01, "outside the range"),
    (SINE_SETUP, wire.PARAM_RISE_FALL_RATIO, 50.0, "outside the range"),
    (SINE_SETUP, wire.PARAM_TOP_ASSIST, 1500, "outside the range"),
    (SINE_SETUP, "controller_gain", 3.0, "unknown parameter"),
    (FAST_SETUP, wire.PARAM_RISE_FALL_RATIO, 0.1, "acceleration"),
    (FAST_SETUP, wire.PARAM_UPPER_AMPLITUDE, 350.0, "acceleration"),
    (FAST_SETUP, wire.PARAM_LOWER_AMPLITUDE, 320.0, "acceleration"),
    (FAST_SETUP, wire.PARAM_LOWER_AMPLITUDE, 460.0, "below the usable minimum"),
]

REQUEST_AT_S = 17.3
_outcomes: list[tuple[bool, bool, float]] = []


def running_generator(config, setup) -> TrajectoryGenerator:
    generator = TrajectoryGenerator(config, BUILTIN_PARAMETERS)
    for parameter, value in setup:
        decision = generator.request(0.0, parameter, value)
        assert decision.accepted, decision.reason
    for moment in np.arange(0.0, REQUEST_AT_S, 0.01):
        generator.sample(float(moment))
    return generator


def test_there_are_twenty_impossible_settings():
    assert len(IMPOSSIBLE) == 20


@pytest.mark.parametrize(
    ("setup", "parameter", "value", "words"),
    IMPOSSIBLE,
    ids=[f"{parameter}={value}" for _, parameter, value, _ in IMPOSSIBLE],
)
def test_impossible_setting_is_refused(config, setup, parameter, value, words):
    generator = running_generator(config, setup)
    untouched = running_generator(config, setup)
    settings_before = generator.settings

    decision = generator.request(REQUEST_AT_S, parameter, value)

    times = np.arange(REQUEST_AT_S, REQUEST_AT_S + 20.0, 0.005)
    after = np.array([generator.sample(float(t)).height for t in times])
    expected = np.array([untouched.sample(float(t)).height for t in times])
    deviation = float(np.max(np.abs(after - expected)))
    _outcomes.append((not decision.accepted, bool(decision.reason), deviation))

    assert not decision.accepted
    assert words in decision.reason, decision.reason
    assert generator.settings == settings_before
    assert deviation == 0.0


def test_not_a_number_is_refused(config):
    generator = running_generator(config, SINE_SETUP)
    for value in (math.nan, math.inf, None, True, [1]):
        decision = generator.request(REQUEST_AT_S, wire.PARAM_FREQUENCY, value)
        assert not decision.accepted and decision.reason


def test_refusals_reach_the_gateway_as_ack_with_reason(config, tmp_path):
    """The same twenty requests sent as ``command`` messages to the running program."""
    with UdpRecorder() as control_board, UdpRecorder() as gateway:
        program_config = config.with_network(
            trajectory_port=free_udp_port(),
            control_board_port=control_board.port,
            gateway_port=gateway.port,
        ).with_model_file(tmp_path / "missing.json")
        program = TrajectoryProgram(program_config)
        stop = threading.Event()
        thread = threading.Thread(target=program.run, kwargs={"stop": stop}, daemon=True)
        thread.start()
        sender = CommandSender(("127.0.0.1", program.port), gateway)
        try:
            refused = 0
            for setup, parameter, value, words in IMPOSSIBLE:
                for setup_parameter, setup_value in setup:
                    ack = sender.send(setup_parameter, setup_value)
                    assert ack is not None and ack.accepted, ack
                ack = sender.send(parameter, value)
                assert ack is not None, "no ack within 500 ms"
                assert not ack.accepted
                assert words in ack.reason
                refused += 1
            time.sleep(0.3)
        finally:
            sender.close()
            stop.set()
            thread.join(timeout=3.0)
        assert refused == 20
        assert program.commands_refused == 20
        assert len(control_board.messages(wire.TYPE_TARGET_POINTS)) > 10


def test_record_r4_03(requirement_log):
    assert len(_outcomes) == 20, "the refusal tests did not all run"
    refused = sum(1 for outcome in _outcomes if outcome[0])
    with_reason = sum(1 for outcome in _outcomes if outcome[1])
    deviation = max(outcome[2] for outcome in _outcomes)
    requirement_log.record(
        "R4.3",
        "20 impossible settings requested while a wave runs (out of range, not a number, "
        "unknown, and faster than the model can follow)",
        "20 of 20 refused, each with a reason; target identical to a run without the request",
        f"{refused} of 20 refused, {with_reason} with a reason; "
        f"deviation of the target {deviation:g} mm",
        refused == 20 and with_reason == 20 and deviation == 0.0,
    )

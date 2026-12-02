"""R4.8: without a model parameter file the programs still run.

- The trajectory program runs on the built-in values and reports the missing file.
- The model program reports the missing file and sends no ghost ball.

Both programs are started as their own processes with a configuration that points to a
model parameter file that does not exist.
"""

from __future__ import annotations

import math
import time

import numpy as np
import pytest
from helpers import (
    finish,
    free_udp_port,
    start_script,
    wait_until_bound,
    write_test_config,
)

from ultrasonik_m4 import wire
from ultrasonik_m4.model import BUILTIN_PARAMETERS, ModelParameters, required_speed
from ultrasonik_m4.model_file import load_model_or_builtin
from ultrasonik_m4.programs import ModelProgram, TrajectoryProgram
from ultrasonik_m4.session import read_session
from ultrasonik_m4.standins import CommandSender, StatusPlayer, UdpRecorder

AMPLITUDE_MM = 60.0
FREQUENCY_HZ = 0.5
CENTRE_MM = 500.0
_outcome: dict[str, object] = {}


def expected_feed_forward(model: ModelParameters, times_s: np.ndarray, phase: float) -> np.ndarray:
    """Feed-forward of a steady sine wave  h = c - A cos(w t - phase)  for a model."""
    omega = 2.0 * math.pi * FREQUENCY_HZ
    ahead = times_s + model.tau_bottom_s
    velocity = AMPLITUDE_MM * omega * np.sin(omega * ahead - phase)
    acceleration = AMPLITUDE_MM * omega**2 * np.cos(omega * ahead - phase)
    return np.array(
        [
            required_speed(model, float(a), float(v)) - model.hover_rpm
            for a, v in zip(acceleration, velocity, strict=True)
        ]
    )


def test_trajectory_program_runs_on_builtin_values(tmp_path, synthetic):
    with UdpRecorder() as control_board, UdpRecorder() as gateway:
        command_port = free_udp_port()
        config_file = write_test_config(
            tmp_path,
            trajectory_port=command_port,
            control_board_port=control_board.port,
            gateway_port=gateway.port,
        )
        missing = tmp_path / "no_model_file.json"
        assert not missing.exists()
        process = start_script("run_trajectory.py", "--config", config_file, "--duration", 9.0)
        sender = CommandSender(("127.0.0.1", command_port), gateway)
        try:
            assert wait_until_bound(command_port), "the trajectory program did not start"
            acks = [
                sender.send(wire.PARAM_UPPER_AMPLITUDE, AMPLITUDE_MM),
                sender.send(wire.PARAM_FREQUENCY, FREQUENCY_HZ),
                sender.send(wire.PARAM_MODE, wire.MODE_SINE),
            ]
            # The first cycle starts from the centre; after it the wave is a steady sine.
            time.sleep(1.0 / FREQUENCY_HZ + 1.5)
            control_board.clear()
            time.sleep(2.5)
            records = control_board.records()
        finally:
            sender.close()
            log = finish(process)

    assert all(ack is not None and ack.accepted for ack in acks), acks
    assert "model parameter file not found" in log
    assert missing.name in log

    points: dict[int, wire.TargetPoint] = {}
    for _, datagram in records:
        for point in wire.target_points_from(wire.parse(datagram)).points:
            points[point.t_ms] = point
    assert len(records) >= 60, "the target stream stopped"
    times_s = np.array(sorted(points)) / 1000.0
    heights = np.array([points[t].height_mm for t in sorted(points)])
    sent = np.array([points[t].feed_forward_rpm for t in sorted(points)], dtype=float)

    # Phase of the received sine, from a straight least-squares fit of cos and sin.
    omega = 2.0 * math.pi * FREQUENCY_HZ
    basis = np.column_stack([np.cos(omega * times_s), np.sin(omega * times_s)])
    cosine, sine = np.linalg.lstsq(basis, heights - CENTRE_MM, rcond=None)[0]
    phase = math.atan2(-sine, -cosine)
    fitted = CENTRE_MM - AMPLITUDE_MM * np.cos(omega * times_s - phase)
    assert np.max(np.abs(fitted - heights)) <= 0.1, "the received targets are not the sine"

    builtin = float(
        np.max(np.abs(sent - expected_feed_forward(BUILTIN_PARAMETERS, times_s, phase)))
    )
    other = float(
        np.max(np.abs(sent - expected_feed_forward(synthetic.fit.parameters, times_s, phase)))
    )
    _outcome["trajectory"] = (len(records), builtin, other)
    assert builtin <= 2.0, f"feed-forward differs from the built-in model by {builtin:.1f} rpm"
    assert other > 20.0, "the check cannot tell the built-in model from a fitted one"


def flying_statuses(session_file, seconds: float) -> list:
    statuses = [
        (received, message)
        for received, message in read_session(session_file)
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS
    ]
    flying = [item for item in statuses if item[1][wire.KEY_STATE] == wire.STATE_RUN]
    first = flying[0][0]
    return [item for item in flying if item[0] - first <= seconds * 1000.0]


def test_model_program_sends_no_ghost_ball(tmp_path, synthetic):
    statuses = flying_statuses(synthetic.session_file, 3.0)
    assert len(statuses) >= 80
    with UdpRecorder() as gateway:
        model_port = free_udp_port()
        config_file = write_test_config(tmp_path, model_port=model_port, gateway_port=gateway.port)
        process = start_script("run_model.py", "--config", config_file, "--duration", 7.0)
        try:
            assert wait_until_bound(model_port), "the model program did not start"
            played = StatusPlayer(statuses, ("127.0.0.1", model_port)).play()
            time.sleep(0.3)
            heights = gateway.messages(wire.TYPE_MODEL_HEIGHT)
        finally:
            log = finish(process)

    _outcome["model"] = (played, len(heights))
    assert "model parameter file not found" in log
    assert "no ghost ball is sent without a model parameter file" in log
    assert f"{played} status messages, 0 heights sent" in log, log
    assert heights == []


def test_unusable_model_file_is_reported_and_replaced_by_builtin_values(tmp_path, caplog):
    broken = tmp_path / "model_parameters.json"
    broken.write_text('{"format": "something else"}', encoding="utf-8")
    with caplog.at_level("WARNING"):
        parameters, found = load_model_or_builtin(broken)
    assert parameters is BUILTIN_PARAMETERS and not found
    assert "not usable" in caplog.text

    broken.write_text("not json at all", encoding="utf-8")
    parameters, found = load_model_or_builtin(broken)
    assert parameters is BUILTIN_PARAMETERS and not found


@pytest.mark.parametrize("program_class", [TrajectoryProgram, ModelProgram])
def test_programs_start_without_the_file(config, tmp_path, program_class):
    program_config = config.with_network(trajectory_port=0, model_port=0).with_model_file(
        tmp_path / "missing.json"
    )
    program = program_class(program_config)
    try:
        assert program.model is BUILTIN_PARAMETERS
        assert program.model_file_found is False
        if isinstance(program, ModelProgram):
            assert program.predictor is None
    finally:
        program.close()


def test_record_r4_08(requirement_log):
    assert set(_outcome) == {"trajectory", "model"}, "the missing-file tests did not all run"
    messages, builtin, other = _outcome["trajectory"]
    played, heights = _outcome["model"]
    requirement_log.record(
        "R4.8",
        "Trajectory and model programs started as processes with the model parameter file "
        "removed; a sine wave requested; status messages of a flight played",
        "target stream continues; feed-forward equals the built-in model within 2 rpm; "
        "missing file reported in the log; no model_height sent",
        f"{messages} target messages in 2.5 s; feed-forward within {builtin:.1f} rpm of the "
        f"built-in model (a fitted model would differ by {other:.0f} rpm); missing file "
        f"reported by both programs; {heights} model_height for {played} status messages",
        builtin <= 2.0 and heights == 0,
    )

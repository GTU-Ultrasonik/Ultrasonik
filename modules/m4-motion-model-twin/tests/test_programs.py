"""The two M4 programs survive unexpected errors.

Not a numbered requirement: these tests guard the failure behaviour of Section 7.5 ("if the
trajectory program stops, M3 holds the last target") by making sure the programs do not
stop for an error inside the generator or the predictor.
"""

from __future__ import annotations

import logging

from helpers import free_udp_port, write_test_config

from ultrasonik_m4 import wire
from ultrasonik_m4.config import load_config
from ultrasonik_m4.programs import ModelProgram, TrajectoryProgram


def _trajectory_program(tmp_path, **network):
    path = write_test_config(
        tmp_path,
        trajectory_port=free_udp_port(),
        model_port=free_udp_port(),
        control_board_port=free_udp_port(),
        gateway_port=free_udp_port(),
    )
    config = load_config(path)
    if network:
        config = config.with_network(**network)
    return TrajectoryProgram(config, logging.getLogger("test.trajectory"))


def _command(source: str, parameter: str = wire.PARAM_FREQUENCY, value=0.2) -> wire.Command:
    return wire.Command(
        header=wire.Header(type=wire.TYPE_COMMAND, src=source, session=1, t_ms=0),
        parameter=parameter,
        value=value,
        request_id=7,
    )


def test_an_error_inside_a_command_is_refused_not_fatal(tmp_path, monkeypatch):
    program = _trajectory_program(tmp_path)
    try:

        def broken(*_args, **_kwargs):
            raise RuntimeError("bug")

        monkeypatch.setattr(program.generator, "request", broken)
        decision = program._decide(1.0, _command("m5_gateway"))
        assert not decision.accepted
        assert decision.reason == "internal error: RuntimeError"
        assert program.internal_errors == 1
    finally:
        program.close()


def test_an_error_inside_a_target_message_skips_only_that_message(tmp_path, monkeypatch):
    program = _trajectory_program(tmp_path)
    try:

        def broken(*_args, **_kwargs):
            raise ZeroDivisionError

        original = program.generator.point
        monkeypatch.setattr(program.generator, "point", broken)
        program._tick(100)
        assert program.internal_errors == 1
        assert program.messages_sent == 0
        monkeypatch.setattr(program.generator, "point", original)
        program._tick(133)
        assert program.messages_sent == 1
    finally:
        program.close()


def test_an_error_inside_the_ghost_ball_skips_only_that_status(tmp_path, monkeypatch, synthetic):
    path = write_test_config(
        tmp_path,
        model_file=synthetic.model_file,
        trajectory_port=free_udp_port(),
        model_port=free_udp_port(),
        control_board_port=free_udp_port(),
        gateway_port=free_udp_port(),
    )
    program = ModelProgram(load_config(path), logging.getLogger("test.model"))
    try:
        assert program.predictor is not None

        def broken(*_args, **_kwargs):
            raise ValueError("bug")

        monkeypatch.setattr(program.predictor, "update", broken)
        datagram = wire.encode_status(
            1,
            0,
            state=wire.STATE_RUN,
            mode=wire.MODE_HOLD,
            target_mm=500,
            height_mm=500,
            bottom_rpm=2840,
            bottom_power=500,
            top_power=0,
        )
        program._handle(datagram, 10)
        assert program.internal_errors == 1
        assert program.heights_sent == 0
    finally:
        program.close()

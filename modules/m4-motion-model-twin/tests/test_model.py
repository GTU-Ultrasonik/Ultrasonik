"""Unit tests of the plant model, the model parameter file, the configuration and the
session file: the physics behaves as the equations say and bad input is reported."""

from __future__ import annotations

import math
from dataclasses import replace

import numpy as np
import pytest

from ultrasonik_m4 import wire
from ultrasonik_m4.config import ConfigError, load_config
from ultrasonik_m4.model import (
    BUILTIN_PARAMETERS,
    G_MM_S2,
    BallState,
    ModelError,
    PlantSimulator,
    advance_ball,
    ball_acceleration,
    bottom_speed_after,
    required_speed,
    steady_velocity,
)
from ultrasonik_m4.model_file import ModelFileError, load_model_file, save_model_file
from ultrasonik_m4.session import SessionError, read_session, statuses, write_session
from ultrasonik_m4.synthetic import SYNTHETIC_RIG
from ultrasonik_m4.trajectory import Quintic

MODEL = SYNTHETIC_RIG


# --- Physics ----------------------------------------------------------------------------------


def test_ball_is_in_balance_at_the_hover_speed():
    assert ball_acceleration(MODEL, MODEL.hover_rpm, 0.0) == pytest.approx(0.0, abs=1e-9)


def test_ball_falls_freely_without_air():
    assert ball_acceleration(MODEL, 0.0, 0.0) == pytest.approx(-G_MM_S2)


def test_push_grows_with_the_square_of_the_relative_air_speed():
    double = ball_acceleration(MODEL, 2.0 * MODEL.hover_rpm, 0.0)
    assert double == pytest.approx(G_MM_S2 * (4.0 - 1.0))
    # Air moving down past a rising ball pushes it down.
    fast_ball = 2.0 * MODEL.terminal_velocity_mm_s
    assert ball_acceleration(MODEL, MODEL.hover_rpm, fast_ball) == pytest.approx(-2.0 * G_MM_S2)


@pytest.mark.parametrize("acceleration", [-12000.0, -9000.0, -400.0, 0.0, 350.0, 5000.0])
@pytest.mark.parametrize("velocity", [-300.0, 0.0, 250.0])
def test_required_speed_is_the_model_solved_for_the_speed(acceleration, velocity):
    speed = required_speed(MODEL, acceleration, velocity)
    assert ball_acceleration(MODEL, speed, velocity) == pytest.approx(acceleration, abs=1e-6)


def test_steady_velocity_gives_zero_acceleration():
    speed = MODEL.hover_rpm * 1.08
    velocity = steady_velocity(MODEL, speed)
    assert velocity > 0.0
    assert ball_acceleration(MODEL, speed, velocity) == pytest.approx(0.0, abs=1e-9)


def test_bottom_blower_follows_a_first_order_lag():
    after_tau = bottom_speed_after(MODEL, 1000.0, 3000.0, MODEL.tau_bottom_s)
    assert after_tau == pytest.approx(3000.0 - 2000.0 / math.e)
    assert bottom_speed_after(MODEL, 1000.0, 3000.0, 100.0) == pytest.approx(3000.0)


def test_integration_matches_the_exact_free_fall():
    state = BallState(height_mm=900.0)
    falling = replace(MODEL, terminal_velocity_mm_s=1e12)  # no drag on the moving ball
    result = advance_ball(falling, state, 0.0, 0.0, 0.0, 0.0, 0.2, 0.0, 2000.0)
    assert result.height_mm == pytest.approx(900.0 - 0.5 * G_MM_S2 * 0.2**2, abs=1e-6)
    assert result.velocity_mm_s == pytest.approx(-G_MM_S2 * 0.2, abs=1e-6)


def test_integration_does_not_depend_on_the_message_spacing():
    """One 33 ms step and the same time in 1 ms steps give the same ball (within 0.01 mm)."""
    coarse = BallState(500.0)
    fine = BallState(500.0)
    speed_from, speed_to = MODEL.hover_rpm * 0.97, MODEL.hover_rpm * 1.06
    for _ in range(30):
        coarse = advance_ball(MODEL, coarse, speed_from, speed_to, 0.0, 700.0, 0.033, 20.0, 980.0)
        for part in range(33):
            begin = speed_from + (speed_to - speed_from) * part / 33
            end = speed_from + (speed_to - speed_from) * (part + 1) / 33
            fine = advance_ball(
                MODEL,
                fine,
                begin,
                end,
                700.0 * part / 33,
                700.0 * (part + 1) / 33,
                0.001,
                20.0,
                980.0,
            )
    assert coarse.height_mm == pytest.approx(fine.height_mm, abs=0.01)


def test_ball_rests_on_the_bottom_grille_until_the_air_lifts_it():
    plant = PlantSimulator(MODEL, 20.0, 20.0, 980.0, bottom_rpm=0.0)
    for _ in range(30):
        plant.step(MODEL.hover_rpm * 0.8, 0.0, 1 / 60)
    assert plant.ball.height_mm == 20.0 and plant.ball.velocity_mm_s == 0.0
    for _ in range(120):
        plant.step(MODEL.hover_rpm * 1.15, 0.0, 1 / 60)
    assert plant.ball.height_mm > 30.0


def test_top_blower_adds_to_the_air_speed():
    assert MODEL.assist_speed_equivalent(0) == 0.0
    assert MODEL.assist_speed_equivalent(3) == pytest.approx(MODEL.top_gain_rpm)
    levels = [MODEL.assist_speed_equivalent(level) for level in range(4)]
    assert levels == sorted(levels)


@pytest.mark.parametrize(
    "change",
    [
        {"hover_rpm": 0.0},
        {"hover_rpm": float("nan")},
        {"terminal_velocity_mm_s": -1.0},
        {"tau_bottom_s": 0.0},
        {"top_gain_rpm": -5.0},
        {"bottom_min_rpm": 3500.0},
        {"bottom_max_rpm": 2000.0},
        {"assist_duty_permille": (0, 400, 700)},
        {"assist_duty_permille": (100, 400, 700, 1000)},
        {"assist_duty_permille": (0, 700, 400, 1000)},
        {"assist_duty_permille": (0, 400, 700, 1200)},
    ],
)
def test_meaningless_coefficients_are_rejected(change):
    with pytest.raises(ModelError):
        replace(BUILTIN_PARAMETERS, **change)


# --- Smooth step ------------------------------------------------------------------------------


def test_smooth_step_starts_and_ends_at_rest():
    curve = Quintic.to_rest(2.0, 1.5, 400.0, 0.0, 0.0, 650.0)
    assert curve.at(2.0) == pytest.approx((400.0, 0.0, 0.0))
    assert curve.at(3.5) == (650.0, 0.0, 0.0)
    assert curve.at(99.0) == (650.0, 0.0, 0.0)
    middle = curve.at(2.75)
    assert middle[0] == pytest.approx(525.0)
    assert middle[1] == pytest.approx(1.875 * 250.0 / 1.5)


def test_smooth_step_continues_a_motion_without_a_jump():
    curve = Quintic.to_rest(0.0, 2.0, 100.0, 80.0, -30.0, 300.0)
    assert curve.at(0.0) == pytest.approx((100.0, 80.0, -30.0))
    position, velocity, acceleration = curve.at(2.0 - 1e-9)
    assert position == pytest.approx(300.0, abs=1e-6)
    assert velocity == pytest.approx(0.0, abs=1e-5)
    assert acceleration == pytest.approx(0.0, abs=1e-4)


# --- Model parameter file ---------------------------------------------------------------------


def test_model_file_round_trip(tmp_path):
    path = save_model_file(tmp_path / "sub" / "model.json", MODEL, "unit test", {"note": 1})
    assert load_model_file(path) == MODEL
    assert path.read_bytes().count(b"\r") == 0


@pytest.mark.parametrize(
    "text",
    [
        "{",
        "[]",
        '{"format": "other", "version": 1}',
        '{"format": "ultrasonik-model-parameters", "version": 99}',
        '{"format": "ultrasonik-model-parameters", "version": 1}',
        '{"format": "ultrasonik-model-parameters", "version": 1, "coefficients": {}, "limits": {}}',
    ],
)
def test_unusable_model_files_are_rejected(tmp_path, text):
    path = tmp_path / "model.json"
    path.write_text(text, encoding="utf-8")
    with pytest.raises(ModelFileError):
        load_model_file(path)


def test_model_file_with_impossible_coefficients_is_rejected(tmp_path):
    path = save_model_file(tmp_path / "model.json", MODEL, "unit test")
    path.write_text(
        path.read_text(encoding="utf-8").replace('"hover_rpm": 2840.0', '"hover_rpm": -1.0'),
        encoding="utf-8",
    )
    with pytest.raises(ModelFileError):
        load_model_file(path)


# --- Configuration ----------------------------------------------------------------------------


def test_configuration_of_the_repository_is_valid(config):
    net = config.network
    ports = {net.trajectory_port, net.model_port, net.control_board_port, net.gateway_port}
    assert len(ports) == 4
    assert config.trajectory.send_rate_hz == 30
    assert config.trajectory.horizon_ms == 200
    assert config.ghost.reset_gap_mm == 100.0
    assert config.model_parameter_file.is_absolute()


def test_configuration_errors_name_the_problem(tmp_path, config):
    text = config.source.read_text(encoding="utf-8")
    cases = {
        "trajectory_port = 5006": ("trajectory_port = 70000", "trajectory_port"),
        "send_rate_hz = 30": ("send_rate_hz = 0", "send_rate_hz"),
        "point_interval_ms = 20": ("point_interval_ms = 30", "multiple"),
        "usable_min_mm = 50.0": ("usable_min_mm = 2000.0", "usable_min_mm"),
        "steady_share = 0.80": ("steady_share = 0.95", "shares"),
        "reset_gap_mm = 100.0": ("", "reset_gap_mm"),
        "[ghost]": ("[ghost]\nextra_key = 1", "unknown keys"),
    }
    for index, (old, (new, word)) in enumerate(cases.items()):
        assert old in text
        path = tmp_path / f"case{index}.toml"
        path.write_text(text.replace(old, new), encoding="utf-8")
        with pytest.raises(ConfigError, match=word):
            load_config(path)
    with pytest.raises(ConfigError, match="not found"):
        load_config(tmp_path / "nothing.toml")
    broken = tmp_path / "broken.toml"
    broken.write_text("[network\n", encoding="utf-8")
    with pytest.raises(ConfigError, match="not valid TOML"):
        load_config(broken)


# --- Session file -----------------------------------------------------------------------------


def test_session_file_round_trip(tmp_path):
    lines = [
        (10, wire.model_height_dict(1, 5, 500.0)),
        (
            12,
            wire.status_dict(
                2,
                7,
                state=wire.STATE_RUN,
                mode=wire.MODE_HOLD,
                target_mm=500.0,
                height_mm=498.0,
                bottom_rpm=2840.0,
                bottom_power=660.0,
                top_power=0.0,
            ),
        ),
    ]
    path = write_session(tmp_path / "session.jsonl", lines)
    assert list(read_session(path)) == lines
    ((received, status),) = statuses(path)
    assert received == 12 and status.height_mm == 498.0


def test_broken_session_files_are_reported(tmp_path):
    path = tmp_path / "session.jsonl"
    path.write_text('{"type": "status"}\n', encoding="utf-8")
    with pytest.raises(SessionError, match="no receive time"):
        list(read_session(path))
    path.write_text("{oops\n", encoding="utf-8")
    with pytest.raises(SessionError, match="not valid JSON"):
        list(read_session(path))


def test_synthetic_session_contains_every_state_and_message(synthetic):
    types: dict[str, int] = {}
    states: set[str] = set()
    modes: set[str] = set()
    previous = -1
    for received, message in read_session(synthetic.session_file):
        assert received >= previous
        previous = received
        types[message[wire.KEY_TYPE]] = types.get(message[wire.KEY_TYPE], 0) + 1
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS:
            states.add(message[wire.KEY_STATE])
            modes.add(message[wire.KEY_MODE])
    assert set(types) == {wire.TYPE_HEIGHT, wire.TYPE_STATUS, wire.TYPE_MODEL_HEIGHT}
    assert types[wire.TYPE_HEIGHT] == pytest.approx(2 * types[wire.TYPE_STATUS], abs=2)
    assert states == {wire.STATE_IDLE, wire.STATE_LAUNCH, wire.STATE_RUN, wire.STATE_FAULT}
    assert modes == {wire.MODE_HOLD, wire.MODE_SINE, wire.MODE_ASYMMETRIC}


def test_sampled_times_are_plain_numbers():
    """NumPy arrays work wherever single numbers do (the fit relies on it)."""
    speeds = np.array([MODEL.hover_rpm, MODEL.hover_rpm * 1.1])
    accelerations = ball_acceleration(MODEL, speeds, np.zeros(2))
    assert accelerations[0] == pytest.approx(0.0, abs=1e-9) and accelerations[1] > 0.0

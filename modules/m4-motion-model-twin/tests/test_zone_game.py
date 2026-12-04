"""Zone game of the demo flights (contract 1.1.0): the game board's rules and a simulated player."""

from __future__ import annotations

import json

import numpy as np
import pytest
from helpers import M4_ROOT

from ultrasonik_m4 import wire
from ultrasonik_m4.config import load_config
from ultrasonik_m4.scenario import Scenario, fly, summary
from ultrasonik_m4.simulation import Change
from ultrasonik_m4.synthetic import SYNTHETIC_RIG
from ultrasonik_m4.zone_game import HIGHEST_STRIP_MM, LOWEST_STRIP_MM, ZONES, ZoneGame

FRAME_S = 1.0 / 60.0


def run(game: ZoneGame, heights: list[float], start_s: float = 0.0) -> list[tuple[str, int, int]]:
    seen = []
    for index, height in enumerate(heights):
        game.step(start_s + index * FRAME_S, FRAME_S, height)
        seen.append((game.phase, game.zone, game.score))
    return seen


def test_strips_split_the_tube_into_six_equal_zones() -> None:
    game = ZoneGame(LOWEST_STRIP_MM, HIGHEST_STRIP_MM, np.random.default_rng(0))
    assert game.strip_mm(0) == 100.0
    assert game.strip_mm(ZONES) == 900.0
    assert game.zone_centre_mm(0) == pytest.approx(100.0 + 800.0 / 12)


def test_the_twin_draws_the_strips_at_the_same_heights() -> None:
    sheet = json.loads((M4_ROOT / "twin" / "src" / "dimension_sheet.json").read_text("utf-8"))
    values = {entry["id"]: entry["value"] for entry in sheet["entries"]}
    assert values["led.lowest_strip_height"] == LOWEST_STRIP_MM
    assert values["led.highest_strip_height"] == HIGHEST_STRIP_MM
    assert values["led.strips"] == ZONES + 1


def test_countdown_then_a_point_after_three_seconds_in_the_zone() -> None:
    game = ZoneGame(50.0, 950.0, np.random.default_rng(1))
    game.start(0.0)
    assert game.phase == wire.GAME_COUNTDOWN
    centre = game.zone_centre_mm(game.zone)
    first_zone = game.zone
    seen = run(game, [centre] * int(6.5 / FRAME_S))
    assert seen[int(2.9 / FRAME_S)][0] == wire.GAME_COUNTDOWN
    assert seen[int(3.1 / FRAME_S)][0] == wire.GAME_PLAYING
    assert seen[int(5.9 / FRAME_S)][2] == 0
    assert game.score == 1
    assert game.zone != first_zone


def test_leaving_the_zone_restarts_the_hold_time() -> None:
    game = ZoneGame(50.0, 950.0, np.random.default_rng(2))
    game.start(0.0)
    centre = game.zone_centre_mm(game.zone)
    outside = game.strip_mm(game.zone + 1) + 40.0
    heights = [centre] * int(5.0 / FRAME_S) + [outside] + [centre] * int(2.5 / FRAME_S)
    run(game, heights)
    assert game.score == 0  # 2 s, then out, then 2.5 s: never 3 s in a row


def test_the_game_ends_after_sixty_seconds_of_play() -> None:
    game = ZoneGame(50.0, 950.0, np.random.default_rng(3))
    game.start(0.0)
    run(game, [20.0] * int(64.0 / FRAME_S))
    assert game.phase == wire.GAME_OVER
    assert not game.in_zone


def test_a_flight_with_the_game_shows_it_in_the_status_and_resumes_the_wave() -> None:
    config = load_config()
    scenario = Scenario(
        duration_s=40.0,
        model_file=None,
        noise_mm=1.0,
        fault_at_s=None,
        changes=[
            Change(4.0, wire.PARAM_MODE, wire.MODE_SINE),
            Change(8.0, wire.PARAM_MODE, wire.MODE_GAME),
            Change(14.0, wire.PARAM_FREQUENCY, 0.3),
            Change(34.0, wire.PARAM_MODE, wire.MODE_SINE),
        ],
    )
    result = fly(config, scenario, SYNTHETIC_RIG)
    statuses = [m for _, m in result.session_lines if m[wire.KEY_TYPE] == wire.TYPE_STATUS]
    in_game = [m for m in statuses if m[wire.KEY_MODE] == wire.MODE_GAME]
    phases = {m[wire.KEY_GAME_PHASE] for m in in_game}
    assert phases == {wire.GAME_COUNTDOWN, wire.GAME_PLAYING}
    assert all(m[wire.KEY_TARGET] is None for m in in_game)
    assert max(m[wire.KEY_GAME_SCORE] for m in in_game) >= 2
    assert any(m[wire.KEY_GAME_IN_ZONE] for m in in_game)
    # Outside the game the status carries no game fields and the target again.
    after = [m for m in statuses if m[wire.KEY_T] - 5000 > 36_000]
    assert all(wire.KEY_GAME_ZONE not in m and m[wire.KEY_TARGET] is not None for m in after)
    # The setting sent during the game is kept: the wave after it runs at 0.3 Hz.
    accepted = [d for c, d in result.decisions if c.parameter == wire.PARAM_FREQUENCY]
    assert accepted and accepted[0].accepted
    text = summary(scenario, result, "test")
    assert "Ball vs target after launch (RMS)" in text


def test_status_with_and_without_the_game_fields() -> None:
    plain = wire.status_dict(
        1,
        0,
        state="run",
        mode="hold",
        target_mm=500,
        height_mm=500,
        bottom_rpm=2840,
        bottom_power=660,
        top_power=0,
    )
    assert wire.KEY_GAME_ZONE not in plain
    assert wire.status_from(plain).game_zone is None
    game = wire.status_dict(
        1,
        0,
        state="run",
        mode="game",
        target_mm=None,
        height_mm=420,
        bottom_rpm=2900,
        bottom_power=670,
        top_power=0,
        game_phase="playing",
        game_score=2,
        game_zone=3,
        game_in_zone=True,
    )
    status = wire.status_from(game)
    assert (status.game_zone, status.game_in_zone, status.game_score) == (3, True, 2)

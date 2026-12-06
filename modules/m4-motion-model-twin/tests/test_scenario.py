"""Scenario file: the demo flight chosen by editing a file (scripts/run_scenario.py)."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import pytest

from ultrasonik_m4 import wire
from ultrasonik_m4.config import M4_ROOT, load_config
from ultrasonik_m4.scenario import ScenarioError, fly, load_scenario, summary
from ultrasonik_m4.session import read_session
from ultrasonik_m4.synthetic import SYNTHETIC_RIG

SHORT = """
duration_s = 20
model_file = "missing.json"

[[command]]
at_s = 4
mode = "sine"
frequency = 0.2

[[command]]
at_s = 8
centre = 900
"""


def _write(tmp_path: Path, text: str) -> Path:
    path = tmp_path / "scenario.toml"
    path.write_text(text, encoding="utf-8")
    return path


@pytest.mark.parametrize(
    "name",
    [
        "1_waves.toml",
        "2_refusals.toml",
        "3_game.toml",
        "4_fault.toml",
        "scenario_easy.toml",
        "scenario_hard.toml",
        "scenario_game.toml",
        "scenario_blank.toml",
    ],
)
def test_the_shipped_scenario_files_are_valid(name: str) -> None:
    scenario = load_scenario(M4_ROOT / "demo" / name, M4_ROOT)
    assert bool(scenario.changes) == (name != "scenario_blank.toml")
    assert all(0.0 <= change.time_s < scenario.duration_s for change in scenario.changes)


def test_the_demo_tour_does_what_its_comments_and_commands_md_say() -> None:
    config = load_config(None)
    demo = M4_ROOT / "demo"
    waves = fly(config, load_scenario(demo / "1_waves.toml", M4_ROOT), SYNTHETIC_RIG)
    assert all(decision.accepted for _, decision in waves.decisions)

    refusals = fly(config, load_scenario(demo / "2_refusals.toml", M4_ROOT), SYNTHETIC_RIG)
    answers = [(c.time_s, c.parameter, d.accepted) for c, d in refusals.decisions]
    assert [(t, p) for t, p, accepted in answers if not accepted] == [
        (10.0, "frequency"),
        (17.0, "centre"),
        (24.0, "upper_amplitude"),
        (31.0, "mode"),
        (38.0, "rise_fall_ratio"),
    ]
    # The command refused at 24 s is accepted once the top blower may help.
    assert (45.0, "top_assist", True) in answers
    assert (52.0, "upper_amplitude", True) in answers

    fault = load_scenario(demo / "4_fault.toml", M4_ROOT)
    assert fault.fault_at_s == 20.0


def test_the_hard_scenario_refuses_what_its_comments_say() -> None:
    scenario = load_scenario(M4_ROOT / "demo" / "scenario_hard.toml", M4_ROOT)
    result = fly(load_config(None), scenario, SYNTHETIC_RIG)
    refused = [(c.time_s, c.parameter) for c, decision in result.decisions if not decision.accepted]
    assert refused == [
        (38.0, "frequency"),
        (45.0, "rise_fall_ratio"),
        (55.0, "rise_fall_ratio"),
        (65.0, "centre"),
        (114.0, "frequency"),
    ]


def test_commands_keep_the_order_of_the_file(tmp_path: Path) -> None:
    scenario = load_scenario(_write(tmp_path, SHORT), tmp_path)
    assert [(c.time_s, c.parameter, c.value) for c in scenario.changes] == [
        (4.0, wire.PARAM_MODE, "sine"),
        (4.0, wire.PARAM_FREQUENCY, 0.2),
        (8.0, wire.PARAM_CENTRE, 900),
    ]
    assert scenario.model_file == tmp_path / "missing.json"


@pytest.mark.parametrize(
    ("text", "message"),
    [
        ("duration_s = 2", "duration_s"),
        ("speed = 3", "unknown key"),
        ("[[command]]\nmode = 'sine'", "no at_s"),
        ("[[command]]\nat_s = 99\nmode = 'sine'", "outside the flight"),
        ("[[command]]\nat_s = 3\namplitude = 50", "unknown setting 'amplitude'"),
        ("[[command]]\nat_s = 3", "no setting"),
        ("duration_s = = 3", "not valid TOML"),
        ("[[command]]\nat_s = 3\nmode = 'sine'\nfault_at_s = 10", "above the first"),
    ],
)
def test_a_wrong_file_names_what_to_fix(tmp_path: Path, text: str, message: str) -> None:
    with pytest.raises(ScenarioError, match=message):
        load_scenario(_write(tmp_path, text), tmp_path)


def test_the_flight_answers_every_command_and_is_logged_as_a_session(tmp_path: Path) -> None:
    config = load_config(None)
    scenario = load_scenario(_write(tmp_path, SHORT), tmp_path)
    result = fly(config, scenario, SYNTHETIC_RIG)

    answers = [(change.parameter, decision.accepted) for change, decision in result.decisions]
    assert answers == [("mode", True), ("frequency", True), ("centre", False)]

    types = [message[wire.KEY_TYPE] for _, message in result.session_lines]
    assert types.count(wire.TYPE_COMMAND) == 3
    assert types.count(wire.TYPE_ACK) == 3
    assert wire.TYPE_MODEL_HEIGHT in types

    text = summary(scenario, result, "test model")
    assert "centre = 900  -> REFUSED: peak" in text
    assert "Commands: 3, refused: 1" in text
    assert "Ghost ball vs ball (RMS)" in text


def test_the_script_writes_the_session_and_the_result(tmp_path: Path) -> None:
    scenario = _write(tmp_path, SHORT)
    session = tmp_path / "session.jsonl"
    result = tmp_path / "result.txt"
    done = subprocess.run(
        [
            sys.executable,
            str(M4_ROOT / "scripts" / "run_scenario.py"),
            "--scenario",
            str(scenario),
            "--out",
            str(session),
            "--result",
            str(result),
        ],
        capture_output=True,
        text=True,
        timeout=120,
        check=False,
    )
    assert done.returncode == 0, done.stderr
    assert "REFUSED" in result.read_text(encoding="utf-8")
    assert "built-in values" in result.read_text(encoding="utf-8")
    lines = read_session(session)
    received = [received_ms for received_ms, _ in lines]
    assert received == sorted(received)


def test_the_script_explains_a_wrong_file(tmp_path: Path) -> None:
    done = subprocess.run(
        [
            sys.executable,
            str(M4_ROOT / "scripts" / "run_scenario.py"),
            "--scenario",
            str(_write(tmp_path, "[[command]]\nat_s = 3\namplitude = 50")),
            "--out",
            str(tmp_path / "s.jsonl"),
            "--result",
            str(tmp_path / "r.txt"),
        ],
        capture_output=True,
        text=True,
        timeout=120,
        check=False,
    )
    assert done.returncode == 1
    assert "Cannot fly the scenario: command 1: unknown setting 'amplitude'" in done.stderr


def test_a_fault_can_be_added_and_the_errors_stop_there(tmp_path: Path) -> None:
    config = load_config(None)
    scenario = load_scenario(_write(tmp_path, "fault_at_s = 15\n" + SHORT), tmp_path)
    assert scenario.fault_at_s == 15.0
    result = fly(config, scenario, SYNTHETIC_RIG)
    states = {
        message["state"]
        for _, message in result.session_lines
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS
    }
    assert wire.STATE_FAULT in states
    text = summary(scenario, result, "test model")
    assert "reports a fault at 15 s" in text
    # The ball falls after the fault; the reported tracking error leaves that out.
    error = float(text.split("Ball vs target after launch (RMS): ")[1].split(" mm")[0])
    assert error < 30.0


def test_a_fault_outside_the_flight_is_refused(tmp_path: Path) -> None:
    with pytest.raises(ScenarioError, match="fault_at_s 30 is outside the flight"):
        load_scenario(_write(tmp_path, "duration_s = 20\nfault_at_s = 30"), tmp_path)


def test_the_game_scenario_stops_the_wave_and_keeps_the_settings_for_later() -> None:
    scenario = load_scenario(M4_ROOT / "demo" / "scenario_game.toml", M4_ROOT)
    result = fly(load_config(None), scenario, SYNTHETIC_RIG)
    refused = [(c.time_s, c.parameter) for c, decision in result.decisions if not decision.accepted]
    assert refused == [(36.0, "centre")]

    def target_span(start_s: float, end_s: float) -> float:
        keep = (result.time_s >= start_s) & (result.time_s < end_s)
        return float(result.target_mm[keep].max() - result.target_mm[keep].min())

    assert target_span(18.0, 27.0) < 1.0  # game: the target is the steady centre
    assert target_span(45.0, 54.0) > 350.0  # wave again, with the 200 mm kept from the game

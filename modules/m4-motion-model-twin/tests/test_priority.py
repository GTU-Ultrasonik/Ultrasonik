"""The programs ask for a higher priority and run on when the system refuses it."""

from __future__ import annotations

import logging
import subprocess
import sys

import pytest
from helpers import free_udp_port, script_command, write_test_config

from ultrasonik_m4 import priority


@pytest.mark.skipif(sys.platform == "win32", reason="the nice value exists on Linux only")
def test_refusal_is_reported_and_not_an_error(monkeypatch, caplog):
    def refuse(increment: int) -> int:
        if increment < 0:
            raise PermissionError("not permitted")
        return 0

    monkeypatch.setattr(priority.os, "nice", refuse)
    with caplog.at_level(logging.INFO):
        assert priority.raise_priority(logging.getLogger("test")) is False
    assert "normal priority" in caplog.text


@pytest.mark.skipif(sys.platform == "win32", reason="the nice value exists on Linux only")
def test_nice_value_is_lowered_when_permitted(monkeypatch, caplog):
    values = [0]

    def nice(increment: int) -> int:
        values[0] += increment
        return values[0]

    monkeypatch.setattr(priority.os, "nice", nice)
    with caplog.at_level(logging.INFO):
        assert priority.raise_priority(logging.getLogger("test")) is True
    assert values[0] == -10
    assert "high priority (nice -10)" in caplog.text


@pytest.mark.parametrize("script", ["run_trajectory.py", "run_model.py"])
def test_programs_report_their_priority(tmp_path, script):
    config_file = write_test_config(
        tmp_path, trajectory_port=free_udp_port(), model_port=free_udp_port()
    )
    for extra, expected in (([], True), (["--normal-priority"], False)):
        completed = subprocess.run(
            script_command(script, "--config", config_file, "--duration", 0.5, *extra),
            capture_output=True,
            text=True,
            timeout=60,
        )
        assert completed.returncode == 0, completed.stderr
        assert ("priority" in completed.stderr) is expected, completed.stderr

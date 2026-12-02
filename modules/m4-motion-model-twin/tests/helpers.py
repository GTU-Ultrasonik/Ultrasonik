"""Ground truth and small tools shared by the tests.

The closed-form formulas below are written independently of the generator code: they
are the "right answer known in advance" that the targets are compared with.
"""

from __future__ import annotations

import re
import socket
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np

from ultrasonik_m4.config import DEFAULT_CONFIG_PATH
from ultrasonik_m4.trajectory import TrajectoryGenerator

M4_ROOT = Path(__file__).resolve().parents[1]


def sine_formula(t, centre, amplitude, frequency, trough_time):
    """Sine wave that is at its lowest point at ``trough_time``."""
    return centre - amplitude * np.cos(2.0 * np.pi * frequency * (np.asarray(t) - trough_time))


def asymmetric_formula(t, centre, upper, lower, frequency, ratio, trough_time):
    """Asymmetric wave: half-cosine rise and half-cosine fall, lowest at ``trough_time``.

    ``ratio`` is the rise time divided by the fall time.
    """
    period = 1.0 / frequency
    rise_time = period * ratio / (1.0 + ratio)
    fall_time = period - rise_time
    since_trough = np.mod(np.asarray(t) - trough_time, period)
    middle = centre + (upper - lower) / 2.0
    half_height = (upper + lower) / 2.0
    rising = since_trough < rise_time
    rise = middle - half_height * np.cos(np.pi * since_trough / rise_time)
    fall = middle + half_height * np.cos(np.pi * (since_trough - rise_time) / fall_time)
    return np.where(rising, rise, fall)


def smooth_step_formula(t, start_time, duration, start_height, end_height):
    """Smooth step used for a change of the hold height (zero velocity and acceleration at
    both ends): h = h0 + (h1 - h0) * (10 u^3 - 15 u^4 + 6 u^5)."""
    u = np.clip((np.asarray(t) - start_time) / duration, 0.0, 1.0)
    return start_height + (end_height - start_height) * (10 * u**3 - 15 * u**4 + 6 * u**5)


def time_of_phase(generator: TrajectoryGenerator, cycles: float, low: float, high: float) -> float:
    """Time at which the running wave has counted ``cycles`` cycles (found by bisection)."""
    for _ in range(80):
        middle = 0.5 * (low + high)
        phase = generator.phase(middle)
        if phase is None or phase < cycles:
            low = middle
        else:
            high = middle
    return 0.5 * (low + high)


def sample_run(generator: TrajectoryGenerator, start: float, end: float, step: float = 0.001):
    """Samples the generator; returns times, heights, velocities and accelerations."""
    times = np.arange(start, end, step)
    samples = np.array([generator.sample(float(t)) for t in times])
    return times, samples[:, 0], samples[:, 1], samples[:, 2]


def free_udp_port() -> int:
    """A UDP port that is free right now on the loopback interface."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def write_test_config(folder: Path, model_file: Path | None = None, **ports: int) -> Path:
    """Copies ``config/m4.toml`` with other ports (and model file) for a stand-alone test."""
    text = DEFAULT_CONFIG_PATH.read_text(encoding="utf-8")
    for name, port in ports.items():
        text, count = re.subn(rf"(?m)^{name}\s*=\s*\d+", f"{name} = {port}", text)
        assert count == 1, f"port '{name}' not found in the configuration"
    model_path = model_file if model_file is not None else folder / "no_model_file.json"
    text, count = re.subn(
        r'(?m)^parameter_file\s*=\s*".*"', f'parameter_file = "{model_path.as_posix()}"', text
    )
    assert count == 1
    target = folder / "m4_test.toml"
    target.write_text(text, encoding="utf-8")
    return target


def script_command(name: str, *arguments: Any) -> list[str]:
    """Command line that starts one of the M4 scripts with the running interpreter."""
    return [sys.executable, str(M4_ROOT / "scripts" / name), *(str(item) for item in arguments)]


def wait_until_bound(port: int, timeout_s: float = 30.0) -> bool:
    """Waits until some program listens on the UDP port (binding it again then fails)."""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            try:
                probe.bind(("127.0.0.1", port))
            except OSError:
                return True
        time.sleep(0.05)
    return False


def start_script(name: str, *arguments: Any) -> subprocess.Popen:
    """Starts one of the M4 scripts as its own process; its log is read from ``stderr``."""
    return subprocess.Popen(script_command(name, *arguments), stderr=subprocess.PIPE)


def finish(process: subprocess.Popen, timeout_s: float = 20.0) -> str:
    """Waits for a script started with ``--duration`` to end and returns its log."""
    try:
        _, log = process.communicate(timeout=timeout_s)
    except subprocess.TimeoutExpired:
        process.kill()
        _, log = process.communicate()
    return log.decode("utf-8", errors="replace")

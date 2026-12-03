"""Scenario file: a simulated flight whose commands and model come from a file.

A scenario file (in ``demo/``, e.g. ``demo/scenario_easy.toml``) lets someone who does not use a
terminal choose what happens in a demo: how long the flight lasts, which model parameter
file the trajectory program and the ghost ball use, and which commands the gateway sends
at which time. ``scripts/run_scenario.py`` flies it on the synthetic rig and writes a
session file for the twin page and a short result file listing every command's answer.

Format (TOML)::

    duration_s = 60                               # length of the flight
    model_file = "demo/model_parameters.json"     # model of the trajectory program and ghost ball
    noise_mm = 1.0                                # camera noise
    fault_at_s = 55                               # optional: the control board reports a fault

    [[command]]
    at_s = 5                                      # when the gateway sends it
    mode = "sine"                                 # one or more settings, sent in this order
    frequency = 0.2

The settings are those of the ``command`` message: ``mode``, ``centre``,
``upper_amplitude``, ``lower_amplitude``, ``frequency``, ``rise_fall_ratio`` and
``top_assist``. Their values are checked by the trajectory program as on the rig: a value
it cannot fly is refused with a reason, not an error of the file.
"""

from __future__ import annotations

import math
import tomllib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import numpy as np

from . import wire
from .config import M4Config
from .model import ModelParameters
from .simulation import Change, SimulationResult, simulate_closed_loop
from .synthetic import SYNTHETIC_RIG

SETTINGS = (
    wire.PARAM_MODE,
    wire.PARAM_CENTRE,
    wire.PARAM_UPPER_AMPLITUDE,
    wire.PARAM_LOWER_AMPLITUDE,
    wire.PARAM_FREQUENCY,
    wire.PARAM_RISE_FALL_RATIO,
    wire.PARAM_TOP_ASSIST,
)
MAX_DURATION_S = 600.0
_SETTLED_S = 3.0  # launch is over: the errors below leave out the first seconds
_TOP_KEYS = ("duration_s", "model_file", "noise_mm", "fault_at_s", "command")


class ScenarioError(ValueError):
    """The scenario file cannot be used; the message says which line to fix."""


@dataclass(frozen=True)
class Scenario:
    duration_s: float
    model_file: Path
    noise_mm: float
    changes: tuple[Change, ...]
    fault_at_s: float | None = None


def _number(value: Any, label: str) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ScenarioError(f"{label} must be a number, got {value!r}")
    return float(value)


def load_scenario(path: Path | str, root: Path) -> Scenario:
    """Reads a scenario file. Relative ``model_file`` paths are taken from ``root``."""
    source = Path(path)
    try:
        with source.open("rb") as handle:
            document = tomllib.load(handle)
    except FileNotFoundError:
        raise ScenarioError(f"scenario file not found: {source}") from None
    except tomllib.TOMLDecodeError as error:
        raise ScenarioError(f"{source.name} is not valid TOML: {error}") from None

    unknown = sorted(set(document) - set(_TOP_KEYS))
    if unknown:
        raise ScenarioError(f"unknown key(s) {', '.join(unknown)}; allowed: {', '.join(_TOP_KEYS)}")

    duration = _number(document.get("duration_s", 60.0), "duration_s")
    if not 5.0 <= duration <= MAX_DURATION_S:
        raise ScenarioError(f"duration_s must be between 5 and {MAX_DURATION_S:g} s")

    model_file = document.get("model_file", "demo/model_parameters.json")
    if not isinstance(model_file, str) or not model_file:
        raise ScenarioError("model_file must be a path in quotes")
    model_path = Path(model_file)
    if not model_path.is_absolute():
        model_path = root / model_path

    noise = _number(document.get("noise_mm", 1.0), "noise_mm")
    if not 0.0 <= noise <= 20.0:
        raise ScenarioError("noise_mm must be between 0 and 20")

    fault_at: float | None = None
    if "fault_at_s" in document:
        fault_at = _number(document["fault_at_s"], "fault_at_s")
        if not 0.0 <= fault_at < duration:
            raise ScenarioError(
                f"fault_at_s {fault_at:g} is outside the flight (0 to {duration:g} s)"
            )

    entries = document.get("command", [])
    if not isinstance(entries, list):
        raise ScenarioError("commands are written as [[command]] blocks")
    changes: list[Change] = []
    for number, entry in enumerate(entries, start=1):
        label = f"command {number}"
        if "at_s" not in entry:
            raise ScenarioError(f"{label} has no at_s (the time it is sent)")
        at_s = _number(entry["at_s"], f"{label}: at_s")
        if not 0.0 <= at_s < duration:
            raise ScenarioError(
                f"{label}: at_s {at_s:g} is outside the flight (0 to {duration:g} s)"
            )
        settings = [key for key in entry if key != "at_s"]
        if not settings:
            raise ScenarioError(f"{label} has no setting; use one of {', '.join(SETTINGS)}")
        for key in settings:
            if key in _TOP_KEYS:
                raise ScenarioError(
                    f"{label}: {key} belongs to the whole flight; write it above the first "
                    "[[command]] (a line after [[command]] belongs to that command)"
                )
            if key not in SETTINGS:
                raise ScenarioError(
                    f"{label}: unknown setting {key!r}; allowed: {', '.join(SETTINGS)}"
                )
            changes.append(Change(at_s, key, entry[key]))

    # Same time: keep the order of the file (sorted() is stable).
    ordered = tuple(sorted(changes, key=lambda change: change.time_s))
    return Scenario(duration, model_path, noise, ordered, fault_at)


def fly(
    config: M4Config, scenario: Scenario, model: ModelParameters, seed: int = 396
) -> SimulationResult:
    """Flies the scenario on the synthetic rig and records it as a session.

    ``model`` is what the trajectory program and the ghost ball believe; the flight itself
    happens on the synthetic rig, so a wrong model file
    shows up as a ghost ball that drifts away from the ball and as worse tracking.
    """
    return simulate_closed_loop(
        config,
        generator_model=model,
        plant_model=SYNTHETIC_RIG,
        duration_s=scenario.duration_s,
        changes=scenario.changes,
        noise_mm=scenario.noise_mm,
        seed=seed,
        start_on_grille=True,
        fault_at_s=scenario.fault_at_s,
        record_session=True,
        ghost_model=model,
        record_commands=True,
        play_game=True,
    )


def summary(scenario: Scenario, result: SimulationResult, model_note: str) -> str:
    """Plain-text result: the model used and the answer to every command."""
    lines = [
        f"Flight: {scenario.duration_s:g} s on the synthetic rig, camera noise "
        f"{scenario.noise_mm:g} mm",
        f"Model: {model_note}",
        *(
            [f"Fault: the control board reports a fault at {scenario.fault_at_s:g} s"]
            if scenario.fault_at_s is not None
            else []
        ),
        "",
    ]
    if not result.decisions:
        lines.append("No commands in the scenario: the ball holds the default settings.")
    for change, decision in result.decisions:
        head = f"{change.time_s:6.1f} s  {change.parameter} = {change.value!r}"
        if decision.accepted:
            lines.append(f"{head}  -> accepted")
        else:
            lines.append(f"{head}  -> REFUSED: {decision.reason}")
    # Errors only while the ball is flown: after launch and before a fault.
    end_s = scenario.fault_at_s if scenario.fault_at_s is not None else math.inf
    # In game mode the player flies the ball, not M4: those frames, and the climb back from
    # the grille after a game, are left out.
    flying = (result.time_s >= _SETTLED_S) & (result.time_s < end_s) & ~_after_game(result)
    if flying.any():
        error = float(np.sqrt(np.mean((result.height_mm - result.target_mm)[flying] ** 2)))
        lines += ["", f"Ball vs target after launch (RMS): {error:.1f} mm"]
    ghost = _ghost_error_mm(result, end_s)
    if ghost is not None:
        lines.append(f"Ghost ball vs ball (RMS): {ghost:.1f} mm")
    refused = sum(1 for _, decision in result.decisions if not decision.accepted)
    lines.append(f"Commands: {len(result.decisions)}, refused: {refused}")
    return "\n".join(lines) + "\n"


def _after_game(result: SimulationResult) -> np.ndarray:
    """Frames in game mode and up to _SETTLED_S after a game ended."""
    if len(result.time_s) < 2 or not result.game_active.any():
        return np.zeros(len(result.time_s), dtype=bool)
    frame_s = float(result.time_s[1] - result.time_s[0])
    reach = int(round(_SETTLED_S / frame_s))
    marked = result.game_active.copy()
    for end in np.flatnonzero(result.game_active[:-1] & ~result.game_active[1:]):
        marked[end + 1 : end + 1 + reach] = True
    return marked


def _ghost_error_mm(result: SimulationResult, end_s: float = math.inf) -> float | None:
    """RMS distance between the ghost ball and the simulated ball, from the session."""
    if len(result.time_s) < 2:
        return None
    frame_s = float(result.time_s[1] - result.time_s[0])
    gaps = []
    for _, message in result.session_lines:
        if message.get(wire.KEY_TYPE) != wire.TYPE_MODEL_HEIGHT:
            continue
        time_s = message[wire.KEY_T] / 1000.0
        frame = int(round(time_s / frame_s))
        if _SETTLED_S <= time_s < end_s and frame < len(result.height_mm):
            gaps.append(message[wire.KEY_MODEL_HEIGHT] - result.height_mm[frame])
    if not gaps:
        return None
    return float(np.sqrt(np.mean(np.square(gaps))))

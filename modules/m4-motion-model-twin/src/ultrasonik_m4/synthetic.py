"""Synthetic data for the stand-alone tests and the stand-alone demo of M4.

``SYNTHETIC_RIG`` is a plant with known coefficients. It plays the real rig wherever M4
needs one before the rig exists: the synthetic characterization dataset is measured on
it, and the synthetic sessions are flown on it.
"""

from __future__ import annotations

from dataclasses import replace
from typing import Any

from . import wire
from .config import M4Config
from .model import ModelParameters
from .simulation import Change, simulate_closed_loop

# The known coefficients (ground truth of the fitting test). They differ on purpose from
# the built-in values, so a fit that simply returned its start values would fail.
SYNTHETIC_RIG = ModelParameters(
    hover_rpm=2840.0,
    terminal_velocity_mm_s=1720.0,
    tau_bottom_s=0.12,
    top_gain_rpm=520.0,
    tau_top_s=0.26,
    bottom_min_rpm=900.0,
    bottom_max_rpm=4300.0,
)

# Model of the ghost ball in the sample session shipped with the twin page. The sample must
# not depend on a local fit, so it uses the known coefficients with a hover speed 0.6 % off:
# the gap between the real and the ghost ball stays visible.
SAMPLE_GHOST_MODEL = replace(SYNTHETIC_RIG, hover_rpm=SYNTHETIC_RIG.hover_rpm * 1.006)

DEMO_SESSION_S = 75.0
SAMPLE_SESSION_S = 24.0


def demo_changes() -> list[Change]:
    """Setting changes of the long demo session: every mode and several live changes."""
    return [
        Change(6.0, wire.PARAM_CENTRE, 600.0),
        Change(10.0, wire.PARAM_FREQUENCY, 0.2),
        Change(12.0, wire.PARAM_MODE, wire.MODE_SINE),
        Change(30.0, wire.PARAM_FREQUENCY, 0.3),
        Change(40.0, wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
        Change(41.0, wire.PARAM_RISE_FALL_RATIO, 0.5),
        Change(42.0, wire.PARAM_LOWER_AMPLITUDE, 60.0),
        Change(60.0, wire.PARAM_MODE, wire.MODE_HOLD),
        Change(66.0, wire.PARAM_CENTRE, 400.0),
    ]


def sample_changes() -> list[Change]:
    """Setting changes of the short sample session shipped with the twin page."""
    return [
        Change(3.0, wire.PARAM_FREQUENCY, 0.25),
        Change(4.0, wire.PARAM_MODE, wire.MODE_SINE),
        Change(13.0, wire.PARAM_MODE, wire.MODE_HOLD),
        Change(16.0, wire.PARAM_CENTRE, 650.0),
    ]


def make_session(
    config: M4Config, model: ModelParameters, *, sample: bool = False, seed: int = 396
) -> list[tuple[int, dict[str, Any]]]:
    """Flies a synthetic session and returns the lines of its session file.

    ``model`` is the model the trajectory generator and the ghost ball use (normally the
    fitted one); the flight itself happens on ``SYNTHETIC_RIG``. The session starts idle
    with the ball on the grille and ends with a fault, so every state occurs.
    """
    duration = SAMPLE_SESSION_S if sample else DEMO_SESSION_S
    result = simulate_closed_loop(
        config,
        generator_model=model,
        plant_model=SYNTHETIC_RIG,
        duration_s=duration,
        changes=sample_changes() if sample else demo_changes(),
        noise_mm=1.0,
        seed=seed,
        start_on_grille=True,
        fault_at_s=duration - 3.0,
        record_session=True,
        ghost_model=model,
    )
    return result.session_lines

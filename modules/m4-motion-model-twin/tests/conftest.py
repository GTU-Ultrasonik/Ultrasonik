"""Shared fixtures of the M4 tests.

``requirement_log`` writes one line per verified requirement check to a results file.
``scripts/run_tests.py`` turns that file into the test report.

Two profiles exist, chosen with the environment variable ``M4_TEST_PROFILE``:

- ``quick`` (default): the long-running tests are shortened; used during development and
  for every pull request.
- ``full``: the durations of the documentation (10 minutes of target stream, the whole
  session for the ghost ball); used for the test report of a release or a demo.
"""

from __future__ import annotations

import json
import os
from dataclasses import dataclass
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import pytest

from ultrasonik_m4.config import M4Config, load_config
from ultrasonik_m4.dataset import Run, make_synthetic_dataset, write_dataset
from ultrasonik_m4.fitting import FitResult, fit_model, split_holdout
from ultrasonik_m4.model import ModelParameters
from ultrasonik_m4.model_file import save_model_file
from ultrasonik_m4.session import write_session
from ultrasonik_m4.synthetic import SYNTHETIC_RIG, make_session

M4_ROOT = Path(__file__).resolve().parents[1]
PROFILE = os.environ.get("M4_TEST_PROFILE", "quick")
RESULTS_FILE = Path(
    os.environ.get("M4_RESULTS_FILE", M4_ROOT / "reports" / "_work" / "python_results.jsonl")
)
PLOT_DIR = RESULTS_FILE.parent / "plots"


def pytest_sessionstart(session: pytest.Session) -> None:
    RESULTS_FILE.parent.mkdir(parents=True, exist_ok=True)
    PLOT_DIR.mkdir(parents=True, exist_ok=True)
    RESULTS_FILE.write_text("", encoding="utf-8")


def pytest_report_header(config: pytest.Config) -> str:
    return f"M4 test profile: {PROFILE}"


class RequirementLog:
    """Collects the measured result of every requirement check."""

    def record(
        self,
        requirement: str,
        check: str,
        condition: str,
        measured: str,
        passed: bool | None,
        *,
        note: str = "",
        plot: str | None = None,
    ) -> None:
        """Adds one check. ``passed`` is ``None`` for a check that cannot run without the rig."""
        entry = {
            "requirement": requirement,
            "check": check,
            "condition": condition,
            "measured": measured,
            "passed": None if passed is None else bool(passed),
            "note": note,
            "plot": plot,
            "profile": PROFILE,
            "source": "python",
        }
        with RESULTS_FILE.open("a", encoding="utf-8") as handle:
            handle.write(json.dumps(entry) + "\n")


@pytest.fixture(scope="session")
def requirement_log() -> RequirementLog:
    return RequirementLog()


@pytest.fixture(scope="session")
def profile() -> str:
    return PROFILE


@pytest.fixture(scope="session")
def plot_dir() -> Path:
    return PLOT_DIR


@pytest.fixture(scope="session")
def config() -> M4Config:
    """The configuration of the repository (``config/m4.toml``)."""
    return load_config()


@dataclass
class Synthetic:
    """Everything derived from the synthetic rig: dataset, fit, model file and session."""

    truth: ModelParameters
    runs: list[Run]
    training: list[Run]
    holdout: list[Run]
    fit: FitResult
    dataset_file: Path
    model_file: Path
    session_file: Path


@pytest.fixture(scope="session")
def synthetic(tmp_path_factory: pytest.TempPathFactory, config: M4Config) -> Synthetic:
    """Synthetic dataset from known coefficients, the model fitted to it and a session."""
    folder = tmp_path_factory.mktemp("synthetic")
    runs = make_synthetic_dataset(SYNTHETIC_RIG, config.rig)
    dataset_file = write_dataset(folder / "synthetic_dataset.csv", runs)
    training, holdout = split_holdout(runs)
    fit = fit_model(training)
    model_file = save_model_file(
        folder / "model_parameters.json", fit.parameters, "fit of synthetic_dataset.csv"
    )
    session_file = write_session(
        folder / "synthetic_session.jsonl", make_session(config, fit.parameters)
    )
    return Synthetic(
        SYNTHETIC_RIG, runs, training, holdout, fit, dataset_file, model_file, session_file
    )

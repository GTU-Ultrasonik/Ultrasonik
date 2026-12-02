"""Builds the Module 4 test report from the results the tests wrote.

Every test that verifies a requirement appends one line to a results file: the requirement
ID, what was checked, the pass condition, the measured value and whether it passed. This
module collects those lines and writes the report as Markdown (for reading) and as JSON
(for tools), with the plots next to it.

Result of a requirement:

- ``PASS``       every check of the requirement passed
- ``FAIL``       at least one check failed
- ``PENDING``    a rig-level check is still open (it needs the real rig); the checks that
                 could run passed
- ``UNDECIDED``  a check could not be decided on this computer (for example the drawing
                 speed without a graphics card); the other checks passed
- ``NOT RUN``    no check of the requirement ran
"""

from __future__ import annotations

import json
import shutil
from collections.abc import Iterable, Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

PASS = "PASS"
FAIL = "FAIL"
PENDING = "PENDING"
UNDECIDED = "UNDECIDED"
NOT_RUN = "NOT RUN"


@dataclass(frozen=True)
class Requirement:
    """One requirement of Module 4 with the test that verifies it (documentation, 7.4)."""

    id: str
    level: str
    text: str
    test: str


REQUIREMENTS: tuple[Requirement, ...] = (
    Requirement(
        "R4.1",
        "S",
        "Hold, sine and asymmetric targets match their formulas.",
        "Every mode against the closed-form formulas: equal within 0.1 mm",
    ),
    Requirement(
        "R4.2",
        "S",
        "Changing settings during a run causes no jump.",
        "Change every setting during a run: no added step above 2 mm, no step in velocity; "
        "phase kept on frequency change",
    ),
    Requirement(
        "R4.3",
        "S",
        "Settings the ball cannot follow are refused with a reason.",
        "Request 20 impossible settings: each refused with a reason; current shape continues",
    ),
    Requirement(
        "R4.4",
        "S",
        "Targets are sent steadily and far enough ahead.",
        "Local receiver for 10 min: 30 messages a second, each reaching 200 ms ahead; "
        "no gap above 50 ms",
    ),
    Requirement(
        "R4.5",
        "S",
        "The fitting code recovers known coefficients.",
        "Synthetic data from known coefficients with noise: every coefficient within 10 %",
    ),
    Requirement(
        "R4.6",
        "R",
        "The fitted model predicts the rig.",
        "Steps from the dataset not used for fitting: predicted height within 5 cm RMS over 2 s",
    ),
    Requirement(
        "R4.7",
        "S",
        "Feed-forward reduces tracking error.",
        "Wave on the model with and without feed-forward: tracking error lower with it",
    ),
    Requirement(
        "R4.8",
        "S",
        "Without a model file the programs still run.",
        "Remove the file: generator runs on built-in values and reports the missing file; "
        "no ghost ball",
    ),
    Requirement(
        "R4.9",
        "S",
        "The ghost ball follows the model.",
        "Session file replayed into the model program: model_height equal to the offline "
        "Python result within 1 mm, sent at 30 Hz",
    ),
    Requirement(
        "R4.10",
        "S",
        "The twin scene matches the rig.",
        "Scene sizes against the dimension sheet: within 1 mm",
    ),
    Requirement(
        "R4.11",
        "S",
        "The twin runs smoothly on the demo computer.",
        "Wave session, 5 min: 95th-percentile frame time at most 40 ms, fewer than 50 draw calls",
    ),
    Requirement(
        "R4.12",
        "S",
        "The twin never sends a command and shows every state clearly.",
        "Code check and traffic watch: no command sent; fault, no data and replay each shown; "
        "reconnects within 3 s",
    ),
    Requirement(
        "R4.13",
        "S",
        "M4 runs alone on Windows and Linux.",
        "From a fresh clone on each system: one command runs all tests with the synthetic "
        "dataset and session files and writes the report; the twin page opens a session file; "
        "passes in CI on both",
    ),
    Requirement(
        "7.5",
        "-",
        "Failure behaviour: if the 3D view fails, it shows a message while the dashboard "
        "keeps working.",
        "The 3D view is made to fail inside a host page: message shown, host page keeps working",
    ),
)


@dataclass
class Step:
    """One step of the test command (lint, a test suite, ...)."""

    name: str
    passed: bool | None
    details: str = ""
    seconds: float = 0.0


@dataclass
class ReportInput:
    system: dict[str, str]
    profile: str
    steps: list[Step]
    results: list[dict[str, Any]]
    expected: tuple[str, ...] = field(default_factory=lambda: tuple(r.id for r in REQUIREMENTS))


def load_results(paths: Iterable[Path]) -> list[dict[str, Any]]:
    """Reads the result lines of every existing results file."""
    results: list[dict[str, Any]] = []
    for path in paths:
        if not path.is_file():
            continue
        with path.open("r", encoding="utf-8") as handle:
            for line in handle:
                text = line.strip()
                if text:
                    results.append(json.loads(text))
    return results


def requirement_status(requirement: Requirement, checks: Sequence[dict[str, Any]]) -> str:
    """Result of one requirement from the checks recorded for it."""
    if not checks:
        return NOT_RUN
    if any(check["passed"] is False for check in checks):
        return FAIL
    if all(check["passed"] is True for check in checks):
        return PASS
    return PENDING if requirement.level == "R" else UNDECIDED


def summarise(data: ReportInput) -> list[dict[str, Any]]:
    """One entry per requirement: its result and the checks that were recorded."""
    summary = []
    for requirement in REQUIREMENTS:
        checks = [item for item in data.results if item.get("requirement") == requirement.id]
        status = requirement_status(requirement, checks)
        if status == NOT_RUN and requirement.id not in data.expected:
            continue
        summary.append(
            {
                "id": requirement.id,
                "level": requirement.level,
                "requirement": requirement.text,
                "test": requirement.test,
                "result": status,
                "checks": checks,
            }
        )
    return summary


def overall_passed(data: ReportInput) -> bool:
    """True when every step passed and every expected stand-alone requirement passed.

    A rig-level requirement may be pending and a check may be undecided on this computer;
    neither fails the run. A failed check or a requirement that did not run does.
    """
    if any(step.passed is False for step in data.steps):
        return False
    for entry in summarise(data):
        if entry["result"] in (FAIL, NOT_RUN):
            return False
    return True


def _cell(text: Any) -> str:
    return str(text).replace("|", "\\|").replace("\n", " ")


def _step_result(step: Step) -> str:
    if step.passed is None:
        return "skipped"
    return "passed" if step.passed else "FAILED"


def _check_result(passed: bool | None) -> str:
    if passed is None:
        return "open"
    return PASS if passed else FAIL


def headline(data: ReportInput) -> str:
    """One sentence that sums up the run."""
    summary = summarise(data)
    standalone = [entry for entry in summary if entry["level"] == "S"]
    passed = sum(1 for entry in standalone if entry["result"] == PASS)
    parts = [f"{passed} of {len(standalone)} stand-alone requirements passed"]
    for status, label in ((FAIL, "failed"), (UNDECIDED, "undecided"), (NOT_RUN, "not run")):
        ids = [entry["id"] for entry in summary if entry["result"] == status]
        if ids:
            parts.append(f"{label}: {', '.join(ids)}")
    pending = [entry["id"] for entry in summary if entry["result"] == PENDING]
    if pending:
        parts.append(f"waiting for the rig: {', '.join(pending)}")
    failed_steps = [step.name for step in data.steps if step.passed is False]
    if failed_steps:
        parts.append(f"failed steps: {', '.join(failed_steps)}")
    return "; ".join(parts)


def render_markdown(data: ReportInput) -> str:
    summary = summarise(data)
    lines = ["# Module 4 test report", ""]
    lines.append(
        "Motion Planning, Plant Model and Digital Twin. Written by `python scripts/run_tests.py`."
    )
    lines += ["", "| | |", "|---|---|"]
    for key, value in data.system.items():
        lines.append(f"| {_cell(key)} | {_cell(value)} |")
    lines.append(f"| Profile | {_cell(data.profile)} |")
    lines.append(f"| Result | **{_cell(headline(data))}** |")

    lines += ["", "## Requirements", ""]
    lines.append("| ID | Level | Requirement | Test and pass condition | Result |")
    lines.append("|---|---|---|---|---|")
    for entry in summary:
        lines.append(
            f"| {entry['id']} | {entry['level']} | {_cell(entry['requirement'])} | "
            f"{_cell(entry['test'])} | **{entry['result']}** |"
        )
    lines += [
        "",
        "Levels: S is verified with the module alone; R needs the rig and is verified during "
        "integration. PENDING marks a rig-level check that is still open; UNDECIDED marks a "
        "check that this computer cannot decide.",
    ]

    lines += ["", "## Test steps", ""]
    lines.append("| Step | Result | Time | Details |")
    lines.append("|---|---|---|---|")
    for step in data.steps:
        lines.append(
            f"| {_cell(step.name)} | {_step_result(step)} | {step.seconds:.0f} s | "
            f"{_cell(step.details)} |"
        )

    lines += ["", "## Measured values", ""]
    for entry in summary:
        lines += [f"### {entry['id']}: {entry['requirement']}", ""]
        if not entry["checks"]:
            lines += ["No check of this requirement ran.", ""]
            continue
        lines.append("| Check | Pass condition | Measured | Result |")
        lines.append("|---|---|---|---|")
        for check in entry["checks"]:
            measured = check["measured"]
            if check.get("note"):
                measured = f"{measured} ({check['note']})"
            lines.append(
                f"| {_cell(check['check'])} | {_cell(check['condition'])} | {_cell(measured)} | "
                f"**{_check_result(check['passed'])}** |"
            )
        lines.append("")
        for check in entry["checks"]:
            if check.get("plot"):
                lines += [f"![{entry['id']}](plots/{check['plot']})", ""]
    return "\n".join(lines).rstrip() + "\n"


def write_report(data: ReportInput, folder: Path, plot_source: Path | None = None) -> Path:
    """Writes ``test_report.md``, ``test_report.json`` and the plots into ``folder``."""
    folder.mkdir(parents=True, exist_ok=True)
    plots = folder / "plots"
    if plots.exists():
        shutil.rmtree(plots)
    used = sorted({check["plot"] for check in data.results if check.get("plot")})
    if plot_source is not None and used:
        plots.mkdir(parents=True)
        for name in used:
            source = plot_source / name
            if source.is_file():
                shutil.copyfile(source, plots / name)

    document = {
        "module": "M4",
        "system": data.system,
        "profile": data.profile,
        "passed": overall_passed(data),
        "headline": headline(data),
        "steps": [
            {
                "name": step.name,
                "passed": step.passed,
                "details": step.details,
                "seconds": round(step.seconds, 1),
            }
            for step in data.steps
        ],
        "requirements": summarise(data),
    }
    with (folder / "test_report.json").open("w", encoding="utf-8", newline="\n") as handle:
        json.dump(document, handle, indent=2)
        handle.write("\n")
    report = folder / "test_report.md"
    with report.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(render_markdown(data))
    return report

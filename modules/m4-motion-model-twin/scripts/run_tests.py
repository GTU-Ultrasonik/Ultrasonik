"""Runs every Module 4 test with one command and writes the test report, on Windows and Linux:

    python scripts/run_tests.py

Steps, in this order:

1. lint and formatting of the Python code (ruff)
2. Python tests (pytest): trajectory generator, plant model fit, ghost-ball predictor and
   the programs, with the synthetic dataset and session files
3. twin unit tests (Vitest), twin type check and build, twin browser tests (Playwright)

Afterwards the report is written to ``reports/<date>_<time>_<system>/test_report.md``
(with ``test_report.json`` and the plots) and copied to ``reports/latest/``. The command
ends with exit code 0 when every step and every stand-alone requirement passed.

Options:

    --profile full       durations of the documentation (10 min target stream, 5 min twin
                         drawing, the whole session for the ghost ball); default: quick
    --python-only        skip the twin (for a computer without Node.js)
    --browser-path PATH  Chrome or Chromium for the browser tests (default: Playwright's own
                         Chromium; if it is not downloaded, an installed Chrome, Chromium or
                         Edge)
    --rig-dataset FILE   the characterization dataset measured on the rig: R4.6 is then
                         verified on it instead of being reported as waiting for the rig
    --archive            also store the report in reports/archive/ (kept in the repository)
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, TWIN_DIR, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.report import (  # noqa: E402
    REQUIREMENTS,
    ReportInput,
    Step,
    headline,
    load_results,
    overall_passed,
    summarise,
    write_report,
)

REPORTS = M4_ROOT / "reports"
WORK = REPORTS / "_work"
ARCHIVE = REPORTS / "archive"
PYTHON_REQUIREMENTS = tuple(f"R4.{number}" for number in range(1, 10)) + ("R4.13",)
MISSING_BROWSER = "Executable doesn't exist"
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
COUNT_LINE = re.compile(r"\d+ (passed|failed)")


def system_tag() -> str:
    if sys.platform.startswith("win"):
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    return "linux"


def run_step(name: str, command: list[str], cwd: Path, env: dict[str, str]) -> tuple[Step, str]:
    """Runs one step, shows its output while it runs and returns the step and its output."""
    print(f"\n=== {name}", flush=True)
    print("+ " + " ".join(command), flush=True)
    started = time.monotonic()
    lines: list[str] = []
    try:
        process = subprocess.Popen(
            command,
            cwd=cwd,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
    except OSError as error:
        return Step(name, False, f"could not start: {error}", 0.0), ""
    assert process.stdout is not None
    for line in process.stdout:
        clean = ANSI.sub("", line.rstrip("\r\n"))
        lines.append(clean)
        print(clean, flush=True)
    code = process.wait()
    seconds = time.monotonic() - started
    counts = [line.strip(" =") for line in lines if COUNT_LINE.search(line)]
    details = counts[-1] if counts else next((line for line in reversed(lines) if line.strip()), "")
    if code != 0:
        details = f"exit code {code}: {details}"
    return Step(name, code == 0, details.strip(), seconds), "\n".join(lines)


def skipped(name: str, reason: str) -> Step:
    print(f"\n=== {name}\nskipped: {reason}", flush=True)
    return Step(name, None, f"skipped: {reason}")


def missing(name: str, reason: str) -> Step:
    print(f"\n=== {name}\nNOT RUN: {reason}", flush=True)
    return Step(name, False, reason)


def installed_browser() -> str | None:
    """Path of an installed Chrome, Chromium or Edge, or ``None``."""
    for name in ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser"):
        found = shutil.which(name)
        if found:
            return found
    if sys.platform.startswith("win"):
        roots = [
            os.environ.get(key) for key in ("PROGRAMFILES", "PROGRAMFILES(X86)", "LOCALAPPDATA")
        ]
        for root in filter(None, roots):
            for relative in (
                Path("Google") / "Chrome" / "Application" / "chrome.exe",
                Path("Microsoft") / "Edge" / "Application" / "msedge.exe",
            ):
                candidate = Path(root) / relative
                if candidate.is_file():
                    return str(candidate)
    return None


def run_browser_tests(
    name: str, npm: str, env: dict[str, str], browser: str | None
) -> tuple[Step, str, str]:
    """Runs the Playwright tests with a browser (``None``: Playwright's own Chromium)."""
    browser_env = dict(env)
    browser_env.pop("M4_BROWSER_PATH", None)
    if browser is not None:
        browser_env["M4_BROWSER_PATH"] = browser
    step, output = run_step(name, [npm, "run", "test:browser"], TWIN_DIR, browser_env)
    return step, output, browser or "Playwright Chromium"


def command_version(command: list[str]) -> str:
    try:
        completed = subprocess.run(command, capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return "not found"
    text = (completed.stdout or completed.stderr).strip()
    return text.splitlines()[0] if text else "unknown"


def git_commit() -> str:
    git = shutil.which("git")
    if git is None:
        return "unknown"
    completed = subprocess.run(
        [git, "rev-parse", "--short", "HEAD"], cwd=M4_ROOT, capture_output=True, text=True
    )
    commit = completed.stdout.strip() or "unknown"
    status = subprocess.run(
        [git, "status", "--porcelain", "--", "."], cwd=M4_ROOT, capture_output=True, text=True
    )
    return f"{commit} (with local changes)" if status.stdout.strip() else commit


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--profile", choices=("quick", "full"), default="quick")
    parser.add_argument("--python-only", action="store_true")
    parser.add_argument("--browser-path", default=None)
    parser.add_argument("--rig-dataset", type=Path, default=None)
    parser.add_argument("--archive", action="store_true")
    arguments = parser.parse_args()
    if arguments.rig_dataset is not None and not arguments.rig_dataset.is_file():
        print(f"rig dataset not found: {arguments.rig_dataset}", file=sys.stderr)
        return 2

    started = time.monotonic()
    stamp = datetime.now().strftime("%Y-%m-%d_%H-%M-%S")
    if WORK.exists():
        shutil.rmtree(WORK)
    (WORK / "plots").mkdir(parents=True)

    env = dict(os.environ)
    env.update(
        {
            "M4_TEST_PROFILE": arguments.profile,
            "M4_RESULTS_FILE": str(WORK / "python_results.jsonl"),
            "M4_RESULTS_DIR": str(WORK),
            "PYTHONIOENCODING": "utf-8",
        }
    )
    env.pop("M4_RIG_DATASET", None)
    if arguments.rig_dataset is not None:
        env["M4_RIG_DATASET"] = str(arguments.rig_dataset.resolve())
    python = sys.executable
    steps: list[Step] = []

    # --- Python -----------------------------------------------------------------------------
    steps.append(run_step("ruff check", [python, "-m", "ruff", "check", "."], M4_ROOT, env)[0])
    steps.append(
        run_step(
            "ruff format --check", [python, "-m", "ruff", "format", "--check", "."], M4_ROOT, env
        )[0]
    )
    steps.append(run_step("Python tests (pytest)", [python, "-m", "pytest", "-q"], M4_ROOT, env)[0])

    # --- Twin -------------------------------------------------------------------------------
    twin_names = (
        "twin unit tests (Vitest)",
        "twin type check and build",
        "twin browser tests (Playwright)",
    )
    npm = shutil.which("npm")
    browser_note = "not used"
    if arguments.python_only:
        steps += [skipped(name, "--python-only") for name in twin_names]
    elif npm is None:
        reason = "npm not found: install Node.js 22.12 or newer, then run python scripts/install.py"
        steps += [missing(name, reason) for name in twin_names]
    elif not (TWIN_DIR / "node_modules").is_dir():
        reason = "twin packages not installed: run python scripts/install.py"
        steps += [missing(name, reason) for name in twin_names]
    else:
        steps.append(run_step(twin_names[0], [npm, "run", "test:unit"], TWIN_DIR, env)[0])
        steps.append(run_step(twin_names[1], [npm, "run", "build"], TWIN_DIR, env)[0])
        requested = arguments.browser_path or os.environ.get("M4_BROWSER_PATH")
        step, output, browser_note = run_browser_tests(twin_names[2], npm, env, requested)
        if not step.passed and requested is None and MISSING_BROWSER in output:
            # Playwright's own Chromium is not downloaded: use an installed browser instead.
            fallback = installed_browser()
            if fallback is None:
                step.details = (
                    "no browser found: run python scripts/install.py --browser, "
                    "or pass --browser-path"
                )
            else:
                step, output, browser_note = run_browser_tests(twin_names[2], npm, env, fallback)
        steps.append(step)

    # --- R4.13: this command itself -----------------------------------------------------------
    ran = [step for step in steps if step.passed is not None]
    passed_steps = sum(1 for step in ran if step.passed)
    twin_skipped = arguments.python_only
    in_ci = os.environ.get("GITHUB_ACTIONS") == "true"
    elapsed = time.monotonic() - started
    where = f"CI runner ({platform.system()})" if in_ci else f"this computer ({platform.system()})"
    record = {
        "requirement": "R4.13",
        "check": (
            f"One command on {where}: lint, Python tests with the synthetic dataset and "
            "session files, twin unit tests, twin build and browser tests"
        ),
        "condition": "every step passes",
        "measured": f"{passed_steps} of {len(ran)} steps passed in {elapsed:.0f} s",
        "passed": None if twin_skipped else passed_steps == len(ran),
        "note": "twin skipped (--python-only)"
        if twin_skipped
        else ("CI runs the same command on windows-latest and ubuntu-latest" if in_ci else ""),
        "plot": None,
        "profile": arguments.profile,
        "source": "run_tests.py",
    }
    with (WORK / "runner_results.jsonl").open("w", encoding="utf-8") as handle:
        handle.write(json.dumps(record) + "\n")

    # --- Report -------------------------------------------------------------------------------
    results = load_results(
        [
            WORK / "python_results.jsonl",
            WORK / "twin_unit_results.jsonl",
            WORK / "twin_browser_results.jsonl",
            WORK / "runner_results.jsonl",
        ]
    )
    system = {
        "Date": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "Operating system": platform.platform(),
        "Machine": platform.machine(),
        "Python": platform.python_version(),
        "Node.js": "not used" if arguments.python_only else command_version(["node", "--version"]),
        "Browser for the twin tests": browser_note,
        "Commit": git_commit(),
        "Rig dataset (R4.6)": (
            arguments.rig_dataset.name if arguments.rig_dataset is not None else "not given"
        ),
        "Run by": "GitHub Actions" if in_ci else "run_tests.py",
    }
    expected = PYTHON_REQUIREMENTS if arguments.python_only else tuple(r.id for r in REQUIREMENTS)
    data = ReportInput(system, arguments.profile, steps, results, expected)
    folder = REPORTS / f"{stamp}_{system_tag()}"
    report = write_report(data, folder, plot_source=WORK / "plots")
    latest = REPORTS / "latest"
    if latest.exists():
        shutil.rmtree(latest)
    shutil.copytree(folder, latest)
    if arguments.archive:
        shutil.copytree(folder, ARCHIVE / folder.name, dirs_exist_ok=True)

    # --- Summary -----------------------------------------------------------------------------
    print("\n=== Summary")
    for step in steps:
        result = "skipped" if step.passed is None else ("passed" if step.passed else "FAILED")
        print(f"  {step.name:<34} {result:<8} {step.details}")
    print()
    print(f"  {'Requirement':<12} {'Level':<6} Result")
    for entry in summarise(data):
        print(f"  {entry['id']:<12} {entry['level']:<6} {entry['result']}")
    print()
    print(f"  {headline(data)}")
    print(f"  Report: {report.relative_to(M4_ROOT)}")
    if arguments.archive:
        print(f"  Archived: {(ARCHIVE / folder.name).relative_to(M4_ROOT)}")
    passed = overall_passed(data)
    print(f"\n  {'ALL TESTS PASSED' if passed else 'SOME TESTS FAILED'}")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())

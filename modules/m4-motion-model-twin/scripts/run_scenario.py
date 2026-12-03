"""Flies the scenario file and writes a session for the twin page.

    python scripts/run_scenario.py [--scenario FILE] [--watch]

Reads a scenario file (default ``demo/scenario_easy.toml``: the flight length, the model
parameter file and the commands), flies it on the synthetic rig and writes:

- ``twin/public/scenario_session.jsonl``: press "Scenario" on the twin page to watch the
  ball, the ghost ball and the target;
- ``demo/sessions/last_scenario.jsonl``: the same flight, next to the other session files a
  visitor may open with "Open session file";
- ``data/scenario_result.txt``: the answer to every command (accepted or refused, and why).

With ``--watch`` it keeps running and flies the scenario again every time the scenario
file or the model parameter file is saved, so the files can be edited during a demo without
touching the terminal. The twin page opens each new flight by itself.
"""

from __future__ import annotations

import argparse
import logging
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, TWIN_DIR, configure_logging, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import ConfigError, load_config  # noqa: E402
from ultrasonik_m4.model_file import load_model_or_builtin  # noqa: E402
from ultrasonik_m4.scenario import ScenarioError, fly, load_scenario, summary  # noqa: E402
from ultrasonik_m4.session import write_session  # noqa: E402

SESSION_NAME = "scenario_session.jsonl"
TWIN_PAGE = "http://127.0.0.1:5174/"
POLL_S = 0.5


DEMO_COPY = M4_ROOT / "demo" / "sessions" / "last_scenario.jsonl"


def run_once(scenario_path: Path, config_path: Path | None, out: Path, result_path: Path) -> Path:
    """Flies the scenario once; returns the model file it used (to watch it)."""
    config = load_config(config_path)
    scenario = load_scenario(scenario_path, M4_ROOT)
    model, from_file = load_model_or_builtin(scenario.model_file)
    note = str(scenario.model_file) if from_file else "built-in values (file missing or not usable)"
    result = fly(config, scenario, model)
    lines = sorted(result.session_lines, key=lambda line: line[0])
    write_session(out, lines)
    if out.name == SESSION_NAME:
        write_session(DEMO_COPY, lines)
    text = summary(scenario, result, note)
    result_path.parent.mkdir(parents=True, exist_ok=True)
    result_path.write_text(text, encoding="utf-8")
    print(text, end="")
    print(f"Session: {out}")
    if out.name == SESSION_NAME:
        print(f"Twin page (npm run dev in twin/): {TWIN_PAGE} and press Scenario")
    else:
        print(f"Twin page (npm run dev in twin/): {TWIN_PAGE}?session={out.name}&follow=1")
    return scenario.model_file


def _mtime(path: Path) -> float | None:
    try:
        return path.stat().st_mtime
    except OSError:
        return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--scenario", type=Path, default=M4_ROOT / "demo" / "scenario_easy.toml")
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=TWIN_DIR / "public" / SESSION_NAME)
    parser.add_argument("--result", type=Path, default=M4_ROOT / "data" / "scenario_result.txt")
    parser.add_argument("--watch", action="store_true", help="fly again whenever a file is saved")
    arguments = parser.parse_args()
    configure_logging()
    logging.getLogger("ultrasonik_m4").setLevel(logging.WARNING)

    def attempt() -> Path | None:
        try:
            return run_once(arguments.scenario, arguments.config, arguments.out, arguments.result)
        except (ScenarioError, ConfigError) as error:
            print(f"Cannot fly the scenario: {error}", file=sys.stderr)
            return None

    model_path = attempt()
    if not arguments.watch:
        return 0 if model_path is not None else 1

    print(f"\nWatching {arguments.scenario.name} for changes (Ctrl+C to stop).")
    watched = [arguments.scenario] + ([model_path] if model_path else [])
    stamps = [_mtime(path) for path in watched]
    try:
        while True:
            time.sleep(POLL_S)
            now = [_mtime(path) for path in watched]
            if now == stamps:
                continue
            print("\n--- file saved, flying again ---")
            model_path = attempt()
            watched = [arguments.scenario] + ([model_path] if model_path else [])
            stamps = [_mtime(path) for path in watched]
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    raise SystemExit(main())

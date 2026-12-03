"""Runs the trajectory program: receives ``command``, sends ``target_points`` and ``ack``.

    python scripts/run_trajectory.py [--config FILE] [--duration SECONDS]

Stop it with Ctrl+C.
"""

from __future__ import annotations

import argparse
import logging
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import configure_logging, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.priority import raise_priority  # noqa: E402
from ultrasonik_m4.programs import TrajectoryProgram  # noqa: E402

LOGGER_NAME = "m4.trajectory"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None, help="configuration file")
    parser.add_argument("--model-file", type=Path, default=None, help="model parameter file")
    parser.add_argument("--duration", type=float, default=None, help="stop after this many seconds")
    parser.add_argument(
        "--normal-priority", action="store_true", help="do not ask for a higher priority"
    )
    parser.add_argument("--verbose", action="store_true")
    arguments = parser.parse_args()
    configure_logging(arguments.verbose)
    if not arguments.normal_priority:
        raise_priority(logging.getLogger(LOGGER_NAME))
    config = load_config(arguments.config)
    if arguments.model_file is not None:
        config = config.with_model_file(arguments.model_file)
    program = TrajectoryProgram(config)
    try:
        program.run(duration_s=arguments.duration)
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

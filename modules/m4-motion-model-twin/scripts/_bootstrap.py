"""Shared start-up code of the M4 scripts.

Every script can be started the same way on Windows and Linux:

    python scripts/<name>.py

If the script is not already running inside the M4 virtual environment (``.venv`` in the
module folder, created by ``scripts/install.py``), it starts itself again with that
environment's Python.
"""

from __future__ import annotations

import logging
import os
import subprocess
import sys
from pathlib import Path

M4_ROOT = Path(__file__).resolve().parents[1]
SOURCE_DIR = M4_ROOT / "src"
VENV_DIR = M4_ROOT / ".venv"
TWIN_DIR = M4_ROOT / "twin"


def venv_python() -> Path:
    """Path of the Python interpreter inside the M4 virtual environment."""
    if os.name == "nt":
        return VENV_DIR / "Scripts" / "python.exe"
    return VENV_DIR / "bin" / "python"


def inside_venv() -> bool:
    return Path(sys.prefix).resolve() == VENV_DIR.resolve()


def ensure_environment() -> None:
    """Continues inside the M4 virtual environment and makes the M4 package importable."""
    if not inside_venv():
        python = venv_python()
        if not python.exists():
            raise SystemExit(
                "The M4 environment is not installed yet. Run this first:\n"
                "    python scripts/install.py"
            )
        process = subprocess.Popen([str(python), *sys.argv])
        try:
            code = process.wait()
        except KeyboardInterrupt:
            try:
                code = process.wait(timeout=5)
            except (KeyboardInterrupt, subprocess.TimeoutExpired):
                process.kill()
                code = 130
        raise SystemExit(code)
    if str(SOURCE_DIR) not in sys.path:
        sys.path.insert(0, str(SOURCE_DIR))


def configure_logging(verbose: bool = False) -> None:
    logging.basicConfig(
        level=logging.DEBUG if verbose else logging.INFO,
        format="%(asctime)s %(name)s %(levelname)s %(message)s",
        datefmt="%H:%M:%S",
        stream=sys.stderr,
    )

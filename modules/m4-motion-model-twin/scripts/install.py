"""Installs everything Module 4 needs, with one command on Windows and Linux:

    python scripts/install.py

It creates the virtual environment ``.venv`` in the module folder with the Python that runs
this script (3.11 or newer), installs the pinned packages of ``requirements.txt`` into it and, when
Node.js is available, installs the pinned packages of the twin (``npm ci``).
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, TWIN_DIR, VENV_DIR, venv_python  # noqa: E402


def run(command: list[str], cwd: Path) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, cwd=cwd, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--no-twin", action="store_true", help="skip the twin's npm packages")
    parser.add_argument(
        "--browser",
        action="store_true",
        help="also download the Chromium build used by the twin's browser tests",
    )
    arguments = parser.parse_args()

    if sys.version_info < (3, 11):  # noqa: UP036 (the check is for older interpreters)
        print("Python 3.11 or newer is required.", file=sys.stderr)
        return 1

    if not venv_python().exists():
        run([sys.executable, "-m", "venv", str(VENV_DIR)], M4_ROOT)
    python = str(venv_python())
    run([python, "-m", "pip", "install", "--upgrade", "pip"], M4_ROOT)
    run([python, "-m", "pip", "install", "-r", "requirements.txt"], M4_ROOT)

    if arguments.no_twin:
        print("Twin packages skipped (--no-twin).")
    else:
        npm = shutil.which("npm")
        if npm is None:
            print("Node.js (npm) was not found: the twin packages were not installed.")
            print("The Python programs and tests work without them.")
        else:
            run([npm, "ci"], TWIN_DIR)
            if arguments.browser:
                npx = shutil.which("npx") or "npx"
                run([npx, "playwright", "install", "chromium"], TWIN_DIR)

    print()
    print("Module 4 is installed. Run all tests with:")
    print("    python scripts/run_tests.py")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

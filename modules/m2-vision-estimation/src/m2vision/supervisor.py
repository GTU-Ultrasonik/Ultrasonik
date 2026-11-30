"""Supervisor (Section 5.3): restarts the vision program within 2 s if it ever stops.

    python -m m2vision supervise -- --source camera --status

Everything after `--` is passed to `python -m m2vision run`. The restarted
program picks a new session id, so M3 accepts its heights again, but flying
again still needs Reset, re-arm and Start (Section 2.6). Ctrl+C stops both.
"""
from __future__ import annotations

import os
import subprocess
import sys
import time
from pathlib import Path

RESTART_DELAY_S = 0.2       # small pause so a program that fails at once does not spin
POLL_S = 0.05


def child_cmd(args: list[str]) -> list[str]:
    return [sys.executable, "-m", "m2vision", "run", *args]


def main(argv: list[str]) -> int:
    if argv[:1] == ["--"]:
        argv = argv[1:]
    env = dict(os.environ)
    src = str(Path(__file__).resolve().parents[1])
    env["PYTHONPATH"] = src + os.pathsep + env.get("PYTHONPATH", "")
    restarts = 0
    child = None
    try:
        while True:
            child = subprocess.Popen(child_cmd(argv), env=env)
            print(f"supervisor: child pid {child.pid} (restarts {restarts})", flush=True)
            while child.poll() is None:
                time.sleep(POLL_S)
            print(f"supervisor: child exited with {child.returncode}; restarting", flush=True)
            restarts += 1
            time.sleep(RESTART_DELAY_S)
    except KeyboardInterrupt:
        return 0
    finally:
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(2.0)
            except subprocess.TimeoutExpired:
                child.kill()


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))

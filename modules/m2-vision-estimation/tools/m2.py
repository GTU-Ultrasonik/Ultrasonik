"""Run the M2 program without setting PYTHONPATH (same on Windows and Linux):

    python tools/m2.py run --source synth:wave --view
    python tools/m2.py supervise -- --source camera --status
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from m2vision.__main__ import main  # noqa: E402

if __name__ == "__main__":
    raise SystemExit(main())

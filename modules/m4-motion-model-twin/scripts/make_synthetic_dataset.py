"""Writes a synthetic characterization dataset measured on a plant with known coefficients.

    python scripts/make_synthetic_dataset.py [--out FILE] [--seed N]

It plays the characterization tool of Module 1 until the rig exists.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.dataset import make_synthetic_dataset, write_dataset  # noqa: E402
from ultrasonik_m4.synthetic import SYNTHETIC_RIG  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=M4_ROOT / "data" / "synthetic_dataset.csv")
    parser.add_argument("--seed", type=int, default=396)
    arguments = parser.parse_args()
    config = load_config(arguments.config)
    runs = make_synthetic_dataset(SYNTHETIC_RIG, config.rig, seed=arguments.seed)
    path = write_dataset(arguments.out, runs)
    samples = sum(len(run.time_s) for run in runs)
    print(f"wrote {len(runs)} runs ({samples} samples) to {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

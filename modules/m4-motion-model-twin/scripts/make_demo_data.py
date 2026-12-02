"""Makes the data of the stand-alone demo in one step, on Windows and Linux:

    python scripts/make_demo_data.py

1. a synthetic characterization dataset, measured on a plant with known coefficients
   (it plays Module 1's dataset until the rig exists)       -> data/synthetic_dataset.csv
2. the model fitted to it                                   -> the model parameter file
3. a synthetic session flown with that model                -> data/synthetic_session.jsonl

The paths of steps 2 and 3 follow the configuration file. Afterwards the trajectory and
model programs use the fitted model, and the twin page can open the session.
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
from ultrasonik_m4.fitting import (  # noqa: E402
    COEFFICIENT_NAMES,
    fit_model,
    prediction_error_rms,
    split_holdout,
)
from ultrasonik_m4.model_file import save_model_file  # noqa: E402
from ultrasonik_m4.session import write_session  # noqa: E402
from ultrasonik_m4.synthetic import SYNTHETIC_RIG, make_session  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--seed", type=int, default=396, help="noise seed of the dataset")
    arguments = parser.parse_args()
    config = load_config(arguments.config)
    data = M4_ROOT / "data"

    print("1/3  synthetic characterization dataset")
    runs = make_synthetic_dataset(SYNTHETIC_RIG, config.rig, seed=arguments.seed)
    dataset = write_dataset(data / "synthetic_dataset.csv", runs)
    print(f"     {len(runs)} runs -> {dataset}")

    print("2/3  model fit (SciPy least squares)")
    training, holdout = split_holdout(runs)
    result = fit_model(training)
    for name in COEFFICIENT_NAMES:
        fitted = getattr(result.parameters, name)
        known = getattr(SYNTHETIC_RIG, name)
        print(f"     {name:<24} {fitted:>9.3f}   known {known:>9.3f}   ({fitted / known - 1:+.1%})")
    error = prediction_error_rms(result.parameters, holdout, window_s=2.0)
    print(f"     prediction on {len(holdout)} runs kept back: {error:.1f} mm RMS over 2 s")
    summary = result.summary()
    summary["dataset"] = dataset.name
    summary["holdout_prediction_rms_mm_over_2_s"] = round(error, 2)
    model_file = save_model_file(
        config.model_parameter_file, result.parameters, f"fit of {dataset.name}", summary
    )
    print(f"     -> {model_file}")

    print("3/3  synthetic session")
    lines = make_session(config, result.parameters)
    session = write_session(data / "synthetic_session.jsonl", lines)
    print(f"     {len(lines)} messages -> {session}")
    print()
    print("Open the session in the twin page:  cd twin  then  npm run dev")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

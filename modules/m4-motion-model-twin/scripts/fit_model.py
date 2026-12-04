"""Fits the plant model to a characterization dataset and writes the model parameter file.

    python scripts/fit_model.py [--dataset FILE] [--out FILE] [--holdout N]

Every N-th run with a ball is kept back and used only to check the prediction of the
fitted model (requirement R4.6). With ``--holdout 0`` every run is used for the fit.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.dataset import read_dataset  # noqa: E402
from ultrasonik_m4.fitting import (  # noqa: E402
    COEFFICIENT_NAMES,
    fit_model,
    prediction_error_rms,
    split_holdout,
)
from ultrasonik_m4.model_file import save_model_file  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--dataset", type=Path, default=M4_ROOT / "data" / "synthetic_dataset.csv")
    parser.add_argument("--out", type=Path, default=None, help="model parameter file to write")
    parser.add_argument("--holdout", type=int, default=3, help="keep every N-th ball run back")
    arguments = parser.parse_args()
    config = load_config(arguments.config)
    out = arguments.out or config.model_parameter_file

    runs = read_dataset(arguments.dataset)
    if arguments.holdout >= 2:
        training, holdout = split_holdout(runs, arguments.holdout)
    else:
        training, holdout = list(runs), []
    delay = config.camera_delay_s
    result = fit_model(training, camera_delay_s=delay)

    print(f"dataset: {arguments.dataset} ({len(runs)} runs, {len(holdout)} kept back)")
    for name in (*COEFFICIENT_NAMES, "bottom_min_rpm", "bottom_max_rpm"):
        origin = "fitted" if name in result.fitted else "start value"
        spread = result.relative_error.get(name)
        error_text = f"   +-{spread * 100:.1f} %" if spread is not None else ""
        print(f"  {name:<24} {getattr(result.parameters, name):>10.3f}   ({origin}){error_text}")
    print(f"  camera delay undone: {delay * 1000:.0f} ms (config [model] camera_delay_ms)")
    print(
        f"  height error of the fit: {result.height_rms_mm:.2f} mm RMS; "
        f"measurement noise {result.height_noise_mm:.2f} mm (ratio {result.mismatch_ratio:.1f}, "
        "about 1 when the rig follows the model)"
    )
    for note in result.notes:
        print(f"  note: {note}")

    summary = result.summary()
    summary["dataset"] = arguments.dataset.name
    if holdout:
        error = prediction_error_rms(result.parameters, holdout, window_s=2.0, camera_delay_s=delay)
        summary["holdout_prediction_rms_mm_over_2_s"] = round(error, 2)
        print(f"  prediction on the runs kept back: {error:.1f} mm RMS over 2 s (limit 50 mm)")
    path = save_model_file(out, result.parameters, f"fit of {arguments.dataset.name}", summary)
    print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

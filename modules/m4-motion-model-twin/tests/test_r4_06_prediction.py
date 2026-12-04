"""R4.6: the fitted model predicts the rig (steps not used for fitting, 5 cm RMS over 2 s).

R4.6 is a rig-level requirement: it needs the characterization dataset measured on the
real rig. The rig check runs when the path of that dataset is given in the environment
variable ``M4_RIG_DATASET`` (``python scripts/run_tests.py --rig-dataset FILE`` sets it);
without it the rig check is recorded as still open. The same check is always rehearsed on
the synthetic dataset, so the procedure and the code are proven before the rig week. The
rehearsal is recorded separately and does not count as the rig result.
"""

from __future__ import annotations

import os
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np

from ultrasonik_m4.dataset import read_dataset
from ultrasonik_m4.fitting import (
    _pack,
    _simulate_packed,
    _Trial,
    fit_model,
    prediction_error_rms,
    split_holdout,
)

LIMIT_MM = 50.0
WINDOW_S = 2.0
RIG_DATASET = os.environ.get("M4_RIG_DATASET", "")


def test_runs_kept_back_are_not_used_for_the_fit(synthetic):
    training = {run.run for run in synthetic.training}
    holdout = {run.run for run in synthetic.holdout}
    assert holdout and not (training & holdout)
    assert all(run.has_ball for run in synthetic.holdout)


def test_prediction_on_runs_kept_back(synthetic, requirement_log, plot_dir):
    fitted = synthetic.fit.parameters
    error = prediction_error_rms(fitted, synthetic.holdout, window_s=WINDOW_S)

    run = synthetic.holdout[0]
    trial = _Trial(
        fitted.hover_rpm, fitted.terminal_velocity_mm_s, fitted.top_gain_rpm, fitted.tau_top_s
    )
    figure, axis = plt.subplots(figsize=(9, 3.6))
    axis.plot(run.time_s, run.height_mm, ".", color="0.6", markersize=3, label="measured")
    begin = 0
    first = True
    while begin < len(run.time_s) - 5:
        end = int(np.searchsorted(run.time_s, run.time_s[begin] + WINDOW_S, side="right"))
        piece = type(run)(
            run.run,
            run.test,
            run.time_s[begin:end],
            run.wanted_rpm[begin:end],
            run.bottom_rpm[begin:end],
            run.top_power[begin:end],
            run.height_mm[begin:end],
        )
        if end - begin >= 5:
            predicted = _simulate_packed(trial, _pack([piece]))[0]
            predicted = predicted + float(np.nanmean(piece.height_mm[:3]))
            axis.plot(
                piece.time_s,
                predicted,
                color="tab:orange",
                label="predicted, restarted every 2 s" if first else None,
            )
            first = False
        begin = end
    axis.set_xlabel("time (s)")
    axis.set_ylabel("ball height (mm)")
    axis.set_title(
        f"Run {run.run} ({run.test}), kept back from the fit: prediction over 2 s windows",
        fontsize=10,
    )
    axis.legend(fontsize=8)
    axis.grid(alpha=0.3)
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_06_prediction_rehearsal.png", dpi=110)
    plt.close(figure)

    requirement_log.record(
        "R4.6",
        f"Rehearsal on synthetic data: {len(synthetic.holdout)} runs kept back from the fit, "
        f"prediction restarted from the measured height every {WINDOW_S:g} s",
        f"predicted height within {LIMIT_MM:g} mm RMS over {WINDOW_S:g} s",
        f"{error:.1f} mm RMS",
        error <= LIMIT_MM,
        note="rehearsal only; it does not replace the rig test",
        plot="r4_06_prediction_rehearsal.png",
    )
    assert error <= LIMIT_MM


def test_prediction_on_the_rig_dataset(requirement_log):
    """The rig check itself, on the characterization dataset measured on the rig."""
    condition = f"predicted height within {LIMIT_MM / 10:g} cm RMS over {WINDOW_S:g} s"
    if not RIG_DATASET:
        requirement_log.record(
            "R4.6",
            "Rig test: steps of the rig's characterization dataset that were not used for the fit",
            condition,
            "not measured yet",
            None,
            note="rig-level requirement: run with --rig-dataset FILE once the rig's dataset exists",
        )
        return
    path = Path(RIG_DATASET)
    runs = read_dataset(path)
    training, holdout = split_holdout(runs)
    assert holdout, f"{path.name} has too few runs with a ball to keep any back"
    error = prediction_error_rms(fit_model(training).parameters, holdout, window_s=WINDOW_S)
    requirement_log.record(
        "R4.6",
        f"Rig test: {path.name}, {len(training)} runs used for the fit and {len(holdout)} "
        f"runs with a ball kept back; prediction restarted from the measured height every "
        f"{WINDOW_S:g} s",
        condition,
        f"{error:.1f} mm RMS",
        error <= LIMIT_MM,
    )
    assert error <= LIMIT_MM


def test_a_wrong_model_predicts_worse(synthetic):
    """The check is sensitive: a model 20 % off in hover speed fails the limit."""
    from dataclasses import replace

    wrong = replace(synthetic.fit.parameters, hover_rpm=synthetic.fit.parameters.hover_rpm * 1.2)
    good = prediction_error_rms(synthetic.fit.parameters, synthetic.holdout, window_s=WINDOW_S)
    bad = prediction_error_rms(wrong, synthetic.holdout, window_s=WINDOW_S)
    assert bad > LIMIT_MM > good

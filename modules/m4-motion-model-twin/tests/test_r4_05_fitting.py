"""R4.5: the fitting code recovers known coefficients from noisy synthetic data within 10 %.

The synthetic dataset is measured on a simulated plant whose coefficients are known
(``SYNTHETIC_RIG``). The fit starts from the built-in textbook values, which differ from
the known ones, so a fit that only returned its start values would fail.
"""

from __future__ import annotations

import subprocess
from dataclasses import replace

import matplotlib.pyplot as plt
import numpy as np
import pytest
from helpers import script_command, write_test_config

from ultrasonik_m4.config import load_config
from ultrasonik_m4.dataset import (
    TEST_BALL_STEP,
    TEST_TOP_ASSIST,
    DatasetError,
    Run,
    delayed,
    make_synthetic_dataset,
    read_dataset,
    write_dataset,
)
from ultrasonik_m4.fitting import (
    COEFFICIENT_NAMES,
    FitError,
    _pack,
    _simulate_packed,
    _Trial,
    fit_model,
    split_holdout,
)
from ultrasonik_m4.model import BUILTIN_PARAMETERS, ModelParameters
from ultrasonik_m4.model_file import load_model_file
from ultrasonik_m4.synthetic import SYNTHETIC_RIG

LIMIT_PERCENT = 10.0
EXTRA_SEEDS = (1, 2, 3)
_errors: dict[str, dict[str, float]] = {}


def percent_errors(fitted: ModelParameters, truth: ModelParameters) -> dict[str, float]:
    return {
        name: 100.0 * (getattr(fitted, name) / getattr(truth, name) - 1.0)
        for name in COEFFICIENT_NAMES
    }


def simulated_height(parameters: ModelParameters, run: Run) -> np.ndarray:
    """Height the model predicts for one run, shifted to the measured curve."""
    trial = _Trial(
        parameters.hover_rpm,
        parameters.terminal_velocity_mm_s,
        parameters.top_gain_rpm,
        parameters.tau_top_s,
    )
    simulated = _simulate_packed(trial, _pack([run]))[0]
    return simulated + float(np.nanmean(run.height_mm - simulated))


def test_start_values_differ_from_the_known_coefficients():
    """Otherwise the test could pass without fitting anything."""
    for name in COEFFICIENT_NAMES:
        start, truth = getattr(BUILTIN_PARAMETERS, name), getattr(SYNTHETIC_RIG, name)
        assert abs(start / truth - 1.0) > 0.05, name


def test_fit_recovers_known_coefficients(synthetic):
    errors = percent_errors(synthetic.fit.parameters, synthetic.truth)
    _errors["seed 396 (training runs)"] = errors
    assert set(synthetic.fit.fitted) >= set(COEFFICIENT_NAMES)
    for name, error in errors.items():
        assert abs(error) <= LIMIT_PERCENT, f"{name}: {error:+.2f} %"
    limits = synthetic.fit.parameters
    assert limits.bottom_min_rpm == pytest.approx(synthetic.truth.bottom_min_rpm, rel=0.02)
    assert limits.bottom_max_rpm == pytest.approx(synthetic.truth.bottom_max_rpm, rel=0.02)


@pytest.mark.parametrize("seed", EXTRA_SEEDS)
def test_fit_recovers_known_coefficients_with_other_noise(config, seed):
    runs = make_synthetic_dataset(SYNTHETIC_RIG, config.rig, seed=seed)
    errors = percent_errors(fit_model(runs).parameters, SYNTHETIC_RIG)
    _errors[f"seed {seed}"] = errors
    for name, error in errors.items():
        assert abs(error) <= LIMIT_PERCENT, f"{name}: {error:+.2f} %"


def test_fit_recovers_known_coefficients_with_three_times_the_noise(config):
    runs = make_synthetic_dataset(
        SYNTHETIC_RIG, config.rig, seed=7, noise_height_mm=4.5, noise_rpm=36.0
    )
    errors = percent_errors(fit_model(runs).parameters, SYNTHETIC_RIG)
    _errors["seed 7, three times the noise"] = errors
    for name, error in errors.items():
        assert abs(error) <= LIMIT_PERCENT, f"{name}: {error:+.2f} %"


def test_dataset_file_round_trip(synthetic, tmp_path):
    again = read_dataset(synthetic.dataset_file)
    assert len(again) == len(synthetic.runs)
    for written, read in zip(synthetic.runs, again, strict=True):
        assert read.test == written.test
        assert np.allclose(read.time_s, written.time_s, atol=0.0006)
        assert np.allclose(read.bottom_rpm, written.bottom_rpm, atol=0.51)
        both = np.isfinite(written.height_mm)
        assert np.array_equal(np.isfinite(read.height_mm), both)
        assert np.allclose(read.height_mm[both], written.height_mm[both], atol=0.051)
    copy = write_dataset(tmp_path / "copy.csv", again)
    assert copy.read_text(encoding="utf-8") == synthetic.dataset_file.read_text(encoding="utf-8")


def test_unusable_datasets_are_reported(synthetic, tmp_path):
    no_ball = [run for run in synthetic.runs if not run.has_ball]
    with pytest.raises(FitError, match="no run with ball heights"):
        fit_model(no_ball)

    bad = tmp_path / "bad.csv"
    bad.write_text("run,test,t_ms\n1,speed_step,0\n", encoding="utf-8")
    with pytest.raises(DatasetError, match="missing the columns"):
        read_dataset(bad)


def test_top_blower_coefficients_are_kept_when_it_never_runs(synthetic):
    without_top = [run for run in synthetic.runs if run.test != TEST_TOP_ASSIST]
    result = fit_model(without_top)
    assert "top_gain_rpm" in result.kept and "tau_top_s" in result.kept
    assert result.parameters.top_gain_rpm == BUILTIN_PARAMETERS.top_gain_rpm
    assert any("top blower is never on" in note for note in result.notes)
    assert abs(result.parameters.hover_rpm / SYNTHETIC_RIG.hover_rpm - 1.0) <= 0.10


def test_fit_script_writes_the_model_parameter_file(synthetic, tmp_path):
    """The fitting program as it is started in the demo: dataset in, model file out."""
    out = tmp_path / "model_parameters.json"
    config_file = write_test_config(tmp_path)
    completed = subprocess.run(
        script_command(
            "fit_model.py",
            "--config",
            config_file,
            "--dataset",
            synthetic.dataset_file,
            "--out",
            out,
        ),
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert completed.returncode == 0, completed.stderr
    assert "prediction on the runs kept back" in completed.stdout
    written = load_model_file(out)
    for name, error in percent_errors(written, SYNTHETIC_RIG).items():
        assert abs(error) <= LIMIT_PERCENT, f"{name}: {error:+.2f} %"


def test_record_r4_05(requirement_log, plot_dir, synthetic):
    assert len(_errors) == 2 + len(EXTRA_SEEDS), "the fitting tests did not all run"
    fitted = synthetic.fit.parameters

    figure, axes = plt.subplots(1, 3, figsize=(14, 3.8))
    for axis, test, title in (
        (axes[0], TEST_BALL_STEP, "Ball step run: measured and fitted model"),
        (axes[1], TEST_TOP_ASSIST, "Top-blower run: measured and fitted model"),
    ):
        run = next(run for run in synthetic.training if run.test == test)
        axis.plot(run.time_s, run.height_mm, ".", color="0.6", markersize=3, label="measured")
        axis.plot(run.time_s, simulated_height(fitted, run), color="tab:blue", label="model")
        axis.set_title(title, fontsize=9)
        axis.set_xlabel("time (s)")
        axis.set_ylabel("ball height (mm)")
        axis.grid(alpha=0.3)
        axis.legend(fontsize=8)
    positions = np.arange(len(COEFFICIENT_NAMES))
    width = 0.8 / len(_errors)
    for index, (label, errors) in enumerate(_errors.items()):
        axes[2].bar(
            positions + index * width,
            [errors[name] for name in COEFFICIENT_NAMES],
            width,
            label=label,
        )
    axes[2].axhline(LIMIT_PERCENT, color="tab:red", linestyle="--", linewidth=1)
    axes[2].axhline(-LIMIT_PERCENT, color="tab:red", linestyle="--", linewidth=1)
    axes[2].set_xticks(positions + 0.4 - width / 2)
    axes[2].set_xticklabels(COEFFICIENT_NAMES, fontsize=6, rotation=15)
    axes[2].set_ylabel("error of the fitted coefficient (%)")
    axes[2].set_title("Fitted against known coefficients (limit 10 %)", fontsize=9)
    axes[2].legend(fontsize=6)
    axes[2].grid(alpha=0.3, axis="y")
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_05_fitting.png", dpi=110)
    plt.close(figure)

    worst_name, worst = max(
        ((name, abs(error)) for errors in _errors.values() for name, error in errors.items()),
        key=lambda item: item[1],
    )
    first = _errors["seed 396 (training runs)"]
    listed = ", ".join(f"{name} {first[name]:+.2f} %" for name in COEFFICIENT_NAMES)
    requirement_log.record(
        "R4.5",
        f"SciPy least-squares fit of synthetic datasets from known coefficients with noise "
        f"({len(_errors)} datasets: {len(_errors) - 1} noise seeds and one with three times "
        "the noise)",
        f"every coefficient within {LIMIT_PERCENT:g} % of the known value",
        f"largest error {worst:.2f} % ({worst_name}); first dataset: {listed}",
        worst <= LIMIT_PERCENT,
        plot="r4_05_fitting.png",
    )


# --- Beyond R4.5: a camera that reports heights late --------------------------------------
#
# The R4.5 data are made by the very model being fitted, with heights reported on time. The
# real camera and filter of M2 report them late; config [model] camera_delay_ms undoes that.

CAMERA_DELAY_S = 0.040


def test_camera_delay_is_undone_before_the_fit(synthetic):
    late = [
        Run(
            run.run,
            run.test,
            run.time_s,
            run.wanted_rpm,
            run.bottom_rpm,
            run.top_power,
            delayed(run.time_s, run.height_mm, CAMERA_DELAY_S) if run.has_ball else run.height_mm,
        )
        for run in synthetic.training
    ]
    corrected = percent_errors(
        fit_model(late, camera_delay_s=CAMERA_DELAY_S).parameters, SYNTHETIC_RIG
    )
    assert max(abs(error) for error in corrected.values()) < LIMIT_PERCENT, corrected
    # Without the correction the delay hides in the coefficients: at least one is off by
    # more than the R4.5 limit, although the fit error stays small.
    uncorrected = percent_errors(fit_model(late).parameters, SYNTHETIC_RIG)
    assert max(abs(error) for error in uncorrected.values()) > LIMIT_PERCENT, uncorrected


def test_the_camera_delay_is_read_in_seconds(tmp_path, config):
    text = config.source.read_text(encoding="utf-8")
    path = tmp_path / "delay.toml"
    path.write_text(text.replace("camera_delay_ms = 0.0", "camera_delay_ms = 35"), "utf-8")
    assert load_config(path).camera_delay_s == pytest.approx(0.035)
    assert config.camera_delay_s == 0.0
    path.write_text(text.replace("camera_delay_ms = 0.0", "camera_delay_ms = -5"), "utf-8")
    with pytest.raises(Exception, match="camera_delay_ms"):
        load_config(path)


# --- Beyond R4.5: how far the fit can be trusted ------------------------------------------
#
# The R4.5 data are made by the very model being fitted, so they cannot show what happens
# when the rig does not follow the model. Here the hover speed drifts between runs (as a
# warming blower might).

HOVER_DRIFT = 0.01


def _drifting_rig_runs(config) -> list[Run]:
    """Every second run measured with the hover speed 1 % higher, the others 1 % lower."""
    hover = SYNTHETIC_RIG.hover_rpm
    high = make_synthetic_dataset(
        replace(SYNTHETIC_RIG, hover_rpm=hover * (1 + HOVER_DRIFT)), config.rig, seed=7
    )
    low = make_synthetic_dataset(
        replace(SYNTHETIC_RIG, hover_rpm=hover * (1 - HOVER_DRIFT)), config.rig, seed=8
    )
    return [run if index % 2 == 0 else low[index] for index, run in enumerate(high)]


def test_fit_reports_a_rig_that_does_not_follow_the_model(config, synthetic):
    training, _ = split_holdout(_drifting_rig_runs(config))
    mismatched = fit_model(training)
    # On data made by the model the fit error is about the measurement noise ...
    assert synthetic.fit.mismatch_ratio < 1.5
    assert not any("does not follow the model" in note for note in synthetic.fit.notes)
    # ... on a rig that is not the model it is many times the noise, and the fit says so.
    assert mismatched.mismatch_ratio > 3.0
    assert any("does not follow the model" in note for note in mismatched.notes)


def test_fit_reports_how_well_each_coefficient_is_determined(synthetic):
    fit = synthetic.fit
    ball = ("hover_rpm", "terminal_velocity_mm_s", "top_gain_rpm", "tau_top_s")
    assert set(fit.relative_error) == set(ball)
    assert all(0.0 < value < 0.05 for value in fit.relative_error.values())
    assert len(fit.correlation) == 6
    assert all(-1.0 <= value <= 1.0 for value in fit.correlation.values())
    summary = fit.summary()
    assert set(summary["relative_error"]) == set(ball)
    assert 1.0 < summary["height_noise_mm"] < 2.0  # the synthetic noise is 1.5 mm

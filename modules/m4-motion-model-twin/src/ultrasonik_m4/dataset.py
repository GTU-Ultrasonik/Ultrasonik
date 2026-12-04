"""Characterization dataset: reading, writing and a synthetic generator.

The real dataset is measured once on the rig by the characterization tool of Module 1.
It is a CSV file. Until the contract fixes its columns, the layout below is provisional
and lives only in this file:

    run                 number of the run (one run is one uninterrupted measurement)
    test                kind of test: speed_sweep, speed_step, ball_step or top_assist
    t_ms                time since the start of the run (ms)
    bottom_wanted_rpm   wanted bottom-blower speed (rpm)
    bottom_rpm          measured bottom-blower speed (rpm)
    top_power           top-blower power applied from this sample until the next (per mille)
    height_mm           ball height (mm); empty when no valid height was measured

The synthetic generator plays Module 1: it simulates the same tests on a plant with known
coefficients and adds measurement noise, so the fitting code can be checked against the
coefficients that produced the data.
"""

from __future__ import annotations

import csv
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

import numpy as np

from .config import RigConfig
from .model import ModelParameters, PlantSimulator, steady_velocity

COLUMNS = (
    "run",
    "test",
    "t_ms",
    "bottom_wanted_rpm",
    "bottom_rpm",
    "top_power",
    "height_mm",
)

TEST_SPEED_SWEEP = "speed_sweep"
TEST_SPEED_STEP = "speed_step"
TEST_BALL_STEP = "ball_step"
TEST_TOP_ASSIST = "top_assist"


class DatasetError(ValueError):
    """A dataset file cannot be read."""


@dataclass
class Run:
    """One run of the dataset. ``height_mm`` is NaN where no valid height was measured."""

    run: int
    test: str
    time_s: np.ndarray
    wanted_rpm: np.ndarray
    bottom_rpm: np.ndarray
    top_power: np.ndarray
    height_mm: np.ndarray

    @property
    def has_ball(self) -> bool:
        return bool(np.isfinite(self.height_mm).sum() >= 10)


def write_dataset(path: Path | str, runs: Sequence[Run]) -> Path:
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(COLUMNS)
        for run in runs:
            for index in range(len(run.time_s)):
                height = run.height_mm[index]
                writer.writerow(
                    (
                        run.run,
                        run.test,
                        int(round(run.time_s[index] * 1000.0)),
                        int(round(run.wanted_rpm[index])),
                        int(round(run.bottom_rpm[index])),
                        int(round(run.top_power[index])),
                        "" if not np.isfinite(height) else f"{height:.1f}",
                    )
                )
    return target


def read_dataset(path: Path | str) -> list[Run]:
    source = Path(path)
    rows: dict[int, list[tuple[str, float, float, float, float, float]]] = {}
    with source.open("r", encoding="utf-8", newline="") as handle:
        reader = csv.DictReader(handle)
        missing = [column for column in COLUMNS if column not in (reader.fieldnames or ())]
        if missing:
            raise DatasetError(f"{source} is missing the columns: {', '.join(missing)}")
        for number, row in enumerate(reader, start=2):
            try:
                height = float(row["height_mm"]) if row["height_mm"] != "" else float("nan")
                rows.setdefault(int(row["run"]), []).append(
                    (
                        row["test"],
                        float(row["t_ms"]) / 1000.0,
                        float(row["bottom_wanted_rpm"]),
                        float(row["bottom_rpm"]),
                        float(row["top_power"]),
                        height,
                    )
                )
            except (TypeError, ValueError) as error:
                raise DatasetError(f"{source}, line {number}: {error}") from error
    runs = []
    for run_number in sorted(rows):
        entries = rows[run_number]
        if len(entries) < 2:
            continue
        columns = list(zip(*entries, strict=True))
        runs.append(
            Run(
                run=run_number,
                test=columns[0][0],
                time_s=np.asarray(columns[1], dtype=float),
                wanted_rpm=np.asarray(columns[2], dtype=float),
                bottom_rpm=np.asarray(columns[3], dtype=float),
                top_power=np.asarray(columns[4], dtype=float),
                height_mm=np.asarray(columns[5], dtype=float),
            )
        )
    if not runs:
        raise DatasetError(f"{source} holds no runs")
    return runs


def _simulate_run(
    truth: ModelParameters,
    rig: RigConfig,
    run: int,
    test: str,
    plan: Sequence[tuple[float, float, float]],
    *,
    start_height: float | None,
    start_rpm: float,
    rng: np.random.Generator,
    noise_height_mm: float,
    noise_rpm: float,
    frame_rate_hz: float,
) -> Run:
    """Simulates one run. ``plan`` is a list of (duration s, wanted rpm, top power)."""
    frame_s = 1.0 / frame_rate_hz
    with_ball = start_height is not None
    plant = PlantSimulator(
        truth,
        start_height if with_ball else rig.ball_floor_mm,
        rig.ball_floor_mm,
        rig.ball_ceiling_mm,
        bottom_rpm=start_rpm,
    )
    if with_ball:
        plant.ball.velocity_mm_s = float(steady_velocity(truth, start_rpm))
    times, wanted_list, speeds, powers, heights = [], [], [], [], []
    t = 0.0
    for duration, wanted, top_power in plan:
        for _ in range(int(round(duration * frame_rate_hz))):
            times.append(t)
            wanted_list.append(wanted)
            speeds.append(plant.bottom_rpm + rng.normal(0.0, noise_rpm))
            powers.append(top_power)
            heights.append(
                plant.ball.height_mm + rng.normal(0.0, noise_height_mm)
                if with_ball
                else float("nan")
            )
            plant.step(wanted, top_power, frame_s)
            t += frame_s
    return Run(
        run=run,
        test=test,
        time_s=np.asarray(times),
        wanted_rpm=np.asarray(wanted_list),
        bottom_rpm=np.asarray(speeds),
        top_power=np.asarray(powers),
        height_mm=np.asarray(heights),
    )


def delayed(times: np.ndarray, values: np.ndarray, delay_s: float) -> np.ndarray:
    """What a sensor with a constant delay reports: the value ``delay_s`` seconds earlier.

    Before the first sample the first value is reported."""
    return np.interp(times - delay_s, times, values)


def shift_for_delay(run: Run, delay_s: float) -> Run:
    """Undoes a constant measurement delay of the heights (the camera and filter of M2).

    The height measured at time t shows the ball at t - delay, so the ball's height at t is
    the measurement made at t + delay. Samples whose corrected height would lie after the
    end of the run become NaN (not used).
    """
    if delay_s <= 0.0 or not np.any(np.isfinite(run.height_mm)):
        return run
    valid = np.isfinite(run.height_mm)
    shifted = np.interp(
        run.time_s + delay_s,
        run.time_s[valid],
        run.height_mm[valid],
        left=np.nan,
        right=np.nan,
    )
    shifted[run.time_s + delay_s > run.time_s[valid][-1]] = np.nan
    return Run(
        run.run, run.test, run.time_s, run.wanted_rpm, run.bottom_rpm, run.top_power, shifted
    )


def make_synthetic_dataset(
    truth: ModelParameters,
    rig: RigConfig,
    *,
    seed: int = 396,
    repeats: int = 3,
    noise_height_mm: float = 1.5,
    noise_rpm: float = 12.0,
    frame_rate_hz: float = 60.0,
) -> list[Run]:
    """Simulates the characterization tests on a plant with known coefficients.

    Every test is repeated ``repeats`` times, as Module 1 does on the rig:

    - speed_sweep: the bottom blower steps through its whole speed range, no ball.
    - speed_step:  the bottom blower jumps between two speeds, no ball.
    - ball_step:   the ball floats, then the blower runs a little faster and a little
                   slower than the hover speed, so the ball rises and falls.
    - top_assist:  the bottom blower runs slightly below hover and the top blower is
                   switched on at each assist level.
    """
    rng = np.random.default_rng(seed)
    hover = truth.hover_rpm
    common = {
        "rng": rng,
        "noise_height_mm": noise_height_mm,
        "noise_rpm": noise_rpm,
        "frame_rate_hz": frame_rate_hz,
    }
    runs: list[Run] = []
    number = 0

    for _ in range(repeats):
        number += 1
        levels = np.linspace(truth.bottom_min_rpm, truth.bottom_max_rpm, 8)
        plan = [(1.5, float(level), 0.0) for level in levels]
        runs.append(
            _simulate_run(
                truth,
                rig,
                number,
                TEST_SPEED_SWEEP,
                plan,
                start_height=None,
                start_rpm=float(levels[0]),
                **common,
            )
        )

    span = truth.bottom_max_rpm - truth.bottom_min_rpm
    low_speed = truth.bottom_min_rpm + 0.3 * span
    high_speed = truth.bottom_min_rpm + 0.7 * span
    for _ in range(repeats):
        number += 1
        plan = [(0.8, low_speed, 0.0), (1.2, high_speed, 0.0), (1.2, low_speed, 0.0)]
        runs.append(
            _simulate_run(
                truth,
                rig,
                number,
                TEST_SPEED_STEP,
                plan,
                start_height=None,
                start_rpm=low_speed,
                **common,
            )
        )

    travel_mm = 110.0
    for size in (0.02, 0.04, 0.06):
        leg_s = travel_mm / (truth.terminal_velocity_mm_s * size)
        for repeat in range(repeats):
            number += 1
            plan = [
                (0.6, hover, 0.0),
                (leg_s, hover * (1.0 + size), 0.0),
                (2.0 * leg_s, hover * (1.0 - size), 0.0),
                (leg_s, hover * (1.0 + size), 0.0),
                (0.4, hover, 0.0),
            ]
            runs.append(
                _simulate_run(
                    truth,
                    rig,
                    number,
                    TEST_BALL_STEP,
                    plan,
                    start_height=420.0 + 60.0 * repeat,
                    start_rpm=hover,
                    **common,
                )
            )

    sink = 0.02
    for level in (1, 2, 3):
        duty = float(truth.assist_duty_permille[level])
        gain = truth.top_speed_equivalent(duty) / hover - sink
        rise_s = min(1.6, 0.6 + 140.0 / max(truth.terminal_velocity_mm_s * gain, 1.0))
        for repeat in range(repeats):
            number += 1
            plan = [
                (1.0, hover * (1.0 - sink), 0.0),
                (rise_s, hover * (1.0 - sink), duty),
                (1.0, hover * (1.0 - sink), 0.0),
            ]
            runs.append(
                _simulate_run(
                    truth,
                    rig,
                    number,
                    TEST_TOP_ASSIST,
                    plan,
                    start_height=380.0 + 50.0 * repeat,
                    start_rpm=hover * (1.0 - sink),
                    **common,
                )
            )
    return runs

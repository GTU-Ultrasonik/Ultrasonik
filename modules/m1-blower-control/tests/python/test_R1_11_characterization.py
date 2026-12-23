"""R1.11 / T1.11: the tool runs a test plan unattended and writes a valid dataset.

The blower plan (speed curve, speed sweep, spin-up at 30/60/100 %, steps, top levels;
three repetitions) against the virtual board (the real core and the simulated blower),
then the ball plan (hover speeds, ball steps, top assist) on a simulated ball that plays
M2. Pass: finishes alone; every file passes the dataset validator, and dataset.csv passes
the shared contract's validator. The dataset of this run is kept in
reports/generated/dataset_test_<os> for the report.
"""
import csv
import shutil
import time

import pytest

import characterize as ch
from conftest import GEN, OS
from m1link import VirtualBoard
from simball import SimBallHeights


def run_plan(out, gain=1.0):
    link = VirtualBoard(gain=gain)
    t0 = time.monotonic()
    try:
        runner = ch.Runner(link, ch.Heights(None), log=lambda *_: None)
        runner.run_blower()
    finally:
        link.close()
    meta = {"format": ch.FORMAT_VERSION, "link": "virtual board", "blower": f"simulated (gain {gain})",
            "repeats": ch.REPEATS, "plans": ["blower"], "hover": "not measured (needs the rig and M2, R1.12)"}
    if out.exists():
        shutil.rmtree(out)
    ch.write(runner.rows, out, meta, runner.contract)
    return time.monotonic() - t0


def run_ball_plan(out, ball=None):
    """The ball plan added to the folder of the blower plan, on a simulated ball."""
    link = VirtualBoard()
    ball = ball or SimBallHeights()
    t0 = time.monotonic()
    try:
        runner = ch.Runner(link, ball, log=lambda *_: None, first_run=ch.last_run(out) + 1)
        runner.run_ball()
    finally:
        link.close()
    ch.write(runner.rows, out, {"format": ch.FORMAT_VERSION, "plans": ["ball"], "hover": "measured (simulated ball)"},
             runner.contract, append=True)
    return runner, time.monotonic() - t0


def contract_rows(out):
    with open(out / ch.CONTRACT_FILE, newline="", encoding="utf-8") as fh:
        return list(csv.DictReader(fh))


def test_R1_11_full_plan_unattended_valid_dataset(record):
    out = GEN / f"dataset_test_{OS}"
    seconds = run_plan(out)
    errs = ch.validate(out)
    ch.plots(out)
    assert errs == [], errs
    record("R1.11", "dataset files failing the validator", len(errs), 0, "==", "files")
    record("R1.11", "full plan, 3 repetitions, wall time (virtual board)", seconds, 120, "<=", "s")
    with open(out / "speed_curve.csv", newline="", encoding="utf-8") as fh:
        top = [float(r["rpm_mean"]) for r in csv.DictReader(fh) if r["power_pm"] == "900"]
    assert all(abs(x - 6005) < 60 for x in top), top          # the model's speed at 90 % power
    run_ball_plan(out)
    ch.plots(out)
    errs = ch.validate(out)
    assert errs == [], errs
    record("R1.11", "dataset.csv (contract format) problems, both plans", len(errs), 0, "==", "")


def test_R1_11_dataset_csv_is_the_contract_format(tmp_path):
    out = tmp_path / "ds"
    run_plan(out)
    rows = contract_rows(out)
    assert list(rows[0]) == ch.CONTRACT_COLUMNS
    assert ch.validate_contract(out) == []
    tests = {r["test"] for r in rows}
    assert {"speed_curve", "speed_sweep", "spin_up", "speed_step", "top_levels"} <= tests
    # one run = one test, t_ms from 0 and never back inside a run, bench rows carry power not rpm
    by_run = {}
    for r in rows:
        by_run.setdefault(int(r["run"]), []).append(r)
    for run in by_run.values():
        assert len({r["test"] for r in run}) == 1
        ts = [int(r["t_ms"]) for r in run]
        assert ts[0] == 0 and ts == sorted(ts)
    assert all(r["cmd_rpm"] == "" and r["direct_pwm_pm"] != "" for r in rows if r["test"] == "speed_curve")
    assert all(r["direct_pwm_pm"] == "" and r["height_mm"] == "" for r in rows if r["test"] != "speed_curve")
    sweep = [int(r["cmd_rpm"]) for r in rows if r["test"] == "speed_sweep"]
    assert sorted(set(sweep)) == ch.SWEEP_RPM


@pytest.mark.parametrize("hover,vt", [(3000, 2500), (2000, 1500), (4500, 4000)])
def test_R1_11_ball_plan_on_a_simulated_ball(hover, vt, tmp_path):
    """Rehearsal of the rig plan (R1.12 runs it on the real ball): hover speed found within 1 %,
    ball_step and top_assist runs present with heights, the ball never leaves 150..850 mm."""
    out = tmp_path / "ds"
    run_plan(out)
    runner, _ = run_ball_plan(out, SimBallHeights(hover_rpm=hover, v_terminal_mm_s=vt))
    assert ch.validate(out) == []
    found = [float(r[2]) for r in runner.rows["hover.csv"]]
    assert len(found) == 3 * len(ch.HOVER_MM)
    assert all(abs(f - hover) / hover < 0.01 for f in found), found
    rows = contract_rows(out)
    for test in ("ball_step", "top_assist"):
        runs = {}
        for r in rows:
            if r["test"] == test:
                runs.setdefault(r["run"], []).append(r)
        assert len(runs) == 3 * (len(ch.BALL_STEP_SIZES) if test == "ball_step" else len(ch.TOP_LEVELS) - 1)
        for run in runs.values():
            hs = [float(r["height_mm"]) for r in run if r["height_valid"] == "1"]
            assert len(hs) >= 10 and 150 <= min(hs) and max(hs) <= 850, (test, min(hs), max(hs))
    runs = sorted({int(r["run"]) for r in rows})
    assert runs == list(range(1, len(runs) + 1))           # the ball plan continues the numbering


def test_R1_11_ball_plan_needs_heights_and_the_blower_folder(tmp_path):
    with pytest.raises(SystemExit):
        ch.main(["--plan", "ball", "--out", str(tmp_path)])
    with pytest.raises(SystemExit):
        ch.main(["--plan", "ball", "--heights", "5011", "--out", str(tmp_path / "missing")])


@pytest.mark.parametrize("gain", [0.8, 1.2])
def test_R1_11_plan_also_valid_with_model_error(gain, tmp_path):
    run_plan(tmp_path / "ds", gain)
    assert ch.validate(tmp_path / "ds") == []


def test_R1_11_validator_rejects_broken_datasets(tmp_path):
    out = tmp_path / "ds"
    run_plan(out)
    rows = (out / "spinup.csv").read_text(encoding="utf-8").splitlines()
    (out / "spinup.csv").write_text("\n".join(r for r in rows if not r.startswith("3,")) + "\n", encoding="utf-8")
    assert any("spinup.csv" in e and "repetitions" in e for e in ch.validate(out))
    good = (out / ch.CONTRACT_FILE).read_text(encoding="utf-8")
    (out / ch.CONTRACT_FILE).write_text(good.replace(",speed_sweep,", ",speed_swep,"), encoding="utf-8")
    assert any("no speed_sweep run" in e for e in ch.validate(out))
    (out / ch.CONTRACT_FILE).write_text(good.replace("t_ms,test,run", "time,test,run", 1), encoding="utf-8")
    assert any("dataset.csv" in e and "header" in e for e in ch.validate(out))
    (out / ch.CONTRACT_FILE).write_text(good, encoding="utf-8")
    (out / "top_levels.csv").write_text("rep,level,top_power\n", encoding="utf-8")
    assert any("top_levels.csv: header" in e for e in ch.validate(out))
    (out / "meta.json").unlink()
    assert ch.validate(out) == ["meta.json missing"]

"""R1.11 / T1.11: the tool runs a test plan unattended and writes a valid dataset.

The full plan (speed curve, spin-up at 30/60/100 %, steps, top levels; three
repetitions) against the virtual board (the real core and the simulated blower).
Pass: finishes alone; every file passes the dataset validator. The dataset of this
run is kept in reports/generated/dataset_test_<os> for the report.
"""
import csv
import shutil
import time

import pytest

import characterize as ch
from conftest import GEN, OS
from m1link import VirtualBoard


def run_plan(out, gain=1.0):
    link = VirtualBoard(gain=gain)
    t0 = time.monotonic()
    try:
        runner = ch.Runner(link, ch.Heights(None), log=lambda *_: None)
        runner.run_all(with_hover=False)
    finally:
        link.close()
    meta = {"format": ch.FORMAT_VERSION, "link": "virtual board", "blower": f"simulated (gain {gain})",
            "repeats": ch.REPEATS, "hover": "not measured (needs the rig and M2, R1.12)"}
    if out.exists():
        shutil.rmtree(out)
    ch.write(runner.rows, out, meta)
    return time.monotonic() - t0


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
    (out / "top_levels.csv").write_text("rep,level,top_power\n", encoding="utf-8")
    assert any("top_levels.csv: header" in e for e in ch.validate(out))
    (out / "meta.json").unlink()
    assert ch.validate(out) == ["meta.json missing"]

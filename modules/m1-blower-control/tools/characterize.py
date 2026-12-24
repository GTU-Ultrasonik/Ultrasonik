"""Characterization tool (Section 4.3, R1.11): plays M3, runs test plans unattended,
repeats every test three times and writes the dataset (CSV + plots) for M4 and M3.

    python tools/characterize.py                         # virtual board (simulated blower), fast
    python tools/characterize.py --port COM7             # real board, real time
    python tools/characterize.py --port COM7 --heights 5011   # + M2's heights over UDP (rig)
    python tools/characterize.py --validate reports/generated/dataset_<time>

Two plans:
    blower  (no ball in the tube) speed curve in bench mode (direct power), a speed sweep,
            spin-up at 30/60/100 %, speed steps, top-blower levels
    ball    (rig, ball in the tube, M2's heights) hover speeds at three heights, small speed
            steps around the hover speed (ball_step) and the top-blower assist (top_assist)
    python tools/characterize.py --port COM7 --plan blower                 # ball taken out
    python tools/characterize.py --port COM7 --plan ball --heights 5011 --out <same folder>

Every sample of every run goes into dataset.csv in the format of the shared contract
(shared/contract/protocol.md, Section 6): t_ms,test,run,cmd_rpm,top_level,direct_pwm_pm,rpm,
bottom_power_pm,top_power_pm,m1_state,height_mm,height_valid. One run is one uninterrupted
measurement; t_ms counts from its start. The test names are the ones M4's model fit uses
(speed_sweep, speed_step, ball_step, top_assist) plus M1's own (speed_curve, spin_up,
top_levels, hover). The per-test summaries in DATASET below are M1's own evidence (R1.11).
The ball plan always adds to an existing folder, so both plans form one dataset.
"""
from __future__ import annotations

import argparse
import csv
import json
import os
import platform
import socket
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m1link import (FAULTS, FCMD_BENCH, FCMD_ENABLE, POWER_MAX_PM, RPM_MAX, M3Player,  # noqa: E402
                    SerialBoard, VirtualBoard)

MODULE = Path(__file__).resolve().parents[1]
FORMAT_VERSION = "m1-dataset/0.2"
CONTRACT_FILE = "dataset.csv"
CONTRACT_COLUMNS = ["t_ms", "test", "run", "cmd_rpm", "top_level", "direct_pwm_pm", "rpm", "bottom_power_pm",
                    "top_power_pm", "m1_state", "height_mm", "height_valid"]
CONTRACT_PY = MODULE.parents[1] / "shared" / "contract" / "python"   # the shared validator, if present
REPEATS = 3

DATASET = {
    "speed_curve.csv": ["rep", "power_pm", "rpm_mean", "rpm_std", "samples"],
    "spinup.csv": ["rep", "target_pct", "target_rpm", "first_pulse_ms", "t90_ms", "settle_ms", "fault"],
    "steps.csv": ["rep", "from_rpm", "to_rpm", "overshoot_pct", "settle_ms", "mean_err_pct"],
    "step_traces.csv": ["rep", "test", "t_ms", "rpm_cmd", "rpm", "bottom_pm", "top_pm", "state", "height_mm"],
    "top_levels.csv": ["rep", "level", "top_pm", "bottom_rpm", "height_mm"],
    "hover.csv": ["rep", "height_mm", "hover_rpm", "spread_pct"],
}
CURVE_POWERS = list(range(150, POWER_MAX_PM + 1, 75))
SPINUP_PCT = (30, 60, 100)
STEPS = ((30, 70), (70, 30), (50, 60), (60, 50))
TOP_LEVELS = (0, 1, 2, 3)
SWEEP_RPM = [800 + i * (RPM_MAX - 800) // 7 for i in range(8)]   # speed_sweep: 8 levels, 1.5 s each
BLOWER_FILES = ("speed_curve.csv", "spinup.csv", "steps.csv", "top_levels.csv")
# ball plan (rig): every leg ends early when the ball has moved far enough, so it never leaves the tube
HOVER_MM = (250, 500, 750)
BALL_CENTRE_MM = 500
BALL_STEP_SIZES = (0.02, 0.04, 0.06)    # +-2/4/6 % of the hover speed, as in M4's model fit
BALL_TRAVEL_MM = 100                    # each leg moves the ball about this far
BALL_LEG_MAX_S = 3.0
HOLD_KP = 1.0                           # slow height loop that finds the hover speed: rpm per mm
HOLD_KI = 0.3                           # rpm per mm-second
HOLD_SETTLE_S = 2.0                     # ball within HOLD_BAND_MM for this long -> hover speed
HOLD_BAND_MM = 15
HOLD_MAX_S = 25.0
HOLD_LIFT_RPM_S = 300.0                 # while the ball still rests on the grille the speed rises this fast
HOLD_GRILLE_MM = 60                     # below this the ball counts as resting on the grille
ASSIST_SINK = 0.02                      # bottom blower 2 % below hover: the ball sinks slowly
ASSIST_RISE_MM = 140
ASSIST_RISE_MAX_S = 1.6


class Heights:
    """Optional: M2's height messages over UDP (JSON), latest value with its receive time."""

    def __init__(self, port: int | None) -> None:
        self.h: float | None = None
        self.t = 0.0
        self.enabled = bool(port)
        if port:
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.sock.bind(("0.0.0.0", port))
            self.sock.settimeout(0.2)
            threading.Thread(target=self._run, daemon=True).start()

    def _run(self) -> None:
        while True:
            try:
                d = json.loads(self.sock.recvfrom(4096)[0])
            except (socket.timeout, ValueError):
                continue
            if d.get("type") == "height" and d.get("filt_valid"):
                self.h, self.t = float(d["filt_mm"]), time.monotonic()

    def now(self, sample=None) -> float | str:
        """Latest filtered height (mm), or "" when there is none younger than 200 ms.
        `sample` is the fan_state just received (used by the simulated ball in the tests)."""
        return round(self.h, 1) if self.h is not None and time.monotonic() - self.t < 0.2 else ""


class Runner:
    def __init__(self, link, heights: Heights, log=print, first_run: int = 1) -> None:
        self.m3 = M3Player(link)
        self.heights = heights
        self.log = log
        self.rows = {k: [] for k in DATASET}
        self.contract: list[list] = []          # dataset.csv rows (shared contract format)
        self.run_no = first_run - 1
        self.run_t0: int | None = None
        self.with_ball = False                  # heights are recorded only while the ball plan runs
        self.h_last: float | str = ""
        self.m3.on_sample = self._on_sample     # every fan_state, also while stopping or re-centring

    def ensure_armed(self) -> None:
        s = self.m3.last
        if s is None or s.state not in (1, 2):
            if not self.m3.rearm():
                raise RuntimeError(f"blower controller does not arm (last state {s and s.state_name})")

    def stop(self, seconds: float = 1.5) -> None:
        """Bottom off and let it coast down, armed."""
        self.ensure_armed()
        self.m3.hold(0, seconds)

    def new_run(self, test: str) -> None:
        """Starts one uninterrupted measurement in dataset.csv (t_ms restarts at 0)."""
        self.run_no += 1
        self.run_test = test
        self.run_t0 = None

    def _on_sample(self, cmd: dict, s) -> None:
        self.h_last = self.heights.now(s) if self.with_ball else ""

    def _height(self, s) -> float | str:
        """Height that belongs to fan_state s (read when s arrived)."""
        return self.h_last

    def _record(self, s, rpm: int, top: int, bench: bool, h) -> None:
        t = int(round(s.t_s * 1000))
        if self.run_t0 is None:
            self.run_t0 = t
        self.contract.append([t - self.run_t0, self.run_test, self.run_no, "" if bench else rpm, top,
                              rpm if bench else "", s.rpm, s.bottom_pm, s.top_pm, s.state, h,
                              1 if h != "" else 0])

    def trace(self, rep: int, test: str, rpm: int, seconds: float, top: int = 0, bench: bool = False,
              until=None) -> list:
        """Holds a command for `seconds` (or until `until(height)` is true) and records every fan_state."""
        out = []
        for _ in range(int(round(seconds * 100))):
            stop = False
            for s in self.m3.send(rpm, top, FCMD_ENABLE | (FCMD_BENCH if bench else 0)):
                h = self._height(s)
                row = [rep, test, int(round(s.t_s * 1000)), rpm, s.rpm, s.bottom_pm, s.top_pm, s.state, h]
                out.append(row)
                self.rows["step_traces.csv"].append(row)
                self._record(s, rpm, top, bench, h)
                if s.state == 3:
                    raise RuntimeError(f"fault during {test}: {FAULTS.get(s.fault, s.fault)}")
                stop = stop or (until is not None and h != "" and until(h))
            if stop:
                break
        return out

    # ---- blower plan (no ball)

    def speed_curve(self, rep: int) -> None:
        self.stop()
        self.new_run("speed_curve")
        for pm in CURVE_POWERS:
            self.ensure_armed()
            tr = self.trace(rep, f"curve_{pm}", pm, 1.5, bench=True)
            tail = [r[4] for r in tr if r[2] >= tr[-1][2] - 500]
            mean = sum(tail) / len(tail)
            std = (sum((x - mean) ** 2 for x in tail) / len(tail)) ** 0.5
            self.rows["speed_curve.csv"].append([rep, pm, round(mean, 1), round(std, 1), len(tail)])

    def speed_sweep(self, rep: int) -> None:
        """M4's speed_sweep: the commanded speed steps through the whole range (closed loop)."""
        self.stop()
        self.ensure_armed()
        self.new_run("speed_sweep")
        for rpm in SWEEP_RPM:
            self.trace(rep, f"sweep_{rpm}", rpm, 1.5)

    def spinup(self, rep: int) -> None:
        for pct in SPINUP_PCT:
            self.stop(3.0)                                     # from standstill
            target = int(RPM_MAX * pct / 100)
            self.new_run("spin_up")
            tr = self.trace(rep, f"spinup_{pct}", target, 2.0)
            t0 = tr[0][2] - 10
            first = next((r[2] - t0 for r in tr if r[4] > 0), "")
            t90 = next((r[2] - t0 for r in tr if r[4] >= 0.9 * target), "")
            settle = _settle_ms(tr, target, t0) if t90 != "" else ""
            note = "none" if t90 != "" else "90 % not reached (blower too weak for this speed)"
            self.rows["spinup.csv"].append([rep, pct, target, first, t90, settle, note])

    def steps(self, rep: int) -> None:
        for a, b in STEPS:
            r0, r1 = int(RPM_MAX * a / 100), int(RPM_MAX * b / 100)
            self.ensure_armed()
            self.new_run("speed_step")                         # one run: the speed before and after
            self.trace(rep, f"step_{a}_{b}_pre", r0, 2.0)
            tr = self.trace(rep, f"step_{a}_{b}", r1, 1.5)
            t0 = tr[0][2] - 10
            rpms = [r[4] for r in tr]
            peak = max(rpms) if r1 > r0 else min(rpms)
            over = max(0.0, (peak - r1) if r1 > r0 else (r1 - peak)) / abs(r1 - r0) * 100
            tail = [r[4] for r in tr if r[2] - t0 >= 1000]
            err = sum(abs(x - r1) for x in tail) / len(tail) / r1 * 100
            self.rows["steps.csv"].append([rep, r0, r1, round(over, 2), _settle_ms(tr, r1, t0), round(err, 2)])

    def top_levels(self, rep: int) -> None:
        self.ensure_armed()
        self.new_run("top_levels")
        self.trace(rep, "top_pre", RPM_MAX // 2, 1.5)
        for lvl in TOP_LEVELS:
            tr = self.trace(rep, f"top_{lvl}", RPM_MAX // 2, 1.0, top=lvl)
            last = tr[-1]
            self.rows["top_levels.csv"].append([rep, lvl, last[6], last[4], last[8]])

    # ---- ball plan (rig: ball in the tube, M2's heights)

    def _record_sample(self, rep: int, test: str, rpm: int, top: int, s) -> list:
        h = self._height(s)
        row = [rep, test, int(round(s.t_s * 1000)), rpm, s.rpm, s.bottom_pm, s.top_pm, s.state, h]
        self.rows["step_traces.csv"].append(row)
        self._record(s, rpm, top, False, h)
        if s.state == 3:
            raise RuntimeError(f"fault during {test}: {FAULTS.get(s.fault, s.fault)}")
        return row

    def hold_height(self, rep: int, target: float, test: str = "hover", start_rpm: float | None = None,
                    record: bool = True) -> float | None:
        """Holds the ball at `target` with a slow PI loop on the height and returns the hover speed
        (mean measured speed while the ball stayed within HOLD_BAND_MM for HOLD_SETTLE_S), or None.
        The ball may start on the grille. A slow loop on purpose: it only has to find the speed that
        holds the ball, not to follow anything (M3 does the real control).
        The run is recorded from the moment the ball has left the grille: a ball resting on the grille
        does not follow the free-flight model M4 fits, and such samples spoil the fit."""
        integ = start_rpm if start_rpm is not None else 1500.0
        settled: list[int] = []
        need = int(HOLD_SETTLE_S * 100)
        started = False
        rpm = int(integ)
        for _ in range(int(HOLD_MAX_S * 100)):
            h = self.h_last
            if h != "":
                e = target - h
                lift = HOLD_LIFT_RPM_S * 0.01 if h < HOLD_GRILLE_MM else HOLD_KI * e * 0.01
                integ = min(max(integ + lift, 800.0), RPM_MAX * 0.9)
                rpm = int(min(max(integ + HOLD_KP * e, 800.0), RPM_MAX * 0.9))
                settled = settled + [0] if abs(e) < HOLD_BAND_MM else []
            for s in self.m3.send(rpm, 0, FCMD_ENABLE):
                if record and not started and self.h_last != "" and self.h_last >= HOLD_GRILLE_MM:
                    self.new_run(test)
                    started = True
                if started:
                    self._record_sample(rep, test, rpm, 0, s)
                if settled:
                    settled[-1] = s.rpm
            if len(settled) >= need:
                return sum(settled[-need:]) / need
        return None

    def hover(self, rep: int, targets_mm=HOVER_MM) -> dict[int, float]:
        """Hover speed at each height: from the ball resting on the grille, the slow height loop
        lifts it to the height and holds it there."""
        found_rpm = {}
        for h in targets_mm:
            self.stop(3.0)
            self.ensure_armed()
            m = self.hold_height(rep, h, start_rpm=0.9 * found_rpm[HOVER_MM[0]] if found_rpm else None)
            if m is None:
                self.log(f"hover {h} mm: the ball did not settle within {HOLD_MAX_S:.0f} s")
                continue
            tail = [r[4] for r in self.rows["step_traces.csv"][-int(HOLD_SETTLE_S * 100):]]
            spread = (max(tail) - min(tail)) / m * 100
            self.rows["hover.csv"].append([rep, h, round(m, 1), round(spread, 2)])
            found_rpm[h] = m
        return found_rpm

    def _centre(self, rep: int, hover: float, centre: float = BALL_CENTRE_MM) -> bool:
        """Brings the ball back to the centre height and holds it (not recorded as a run)."""
        return self.hold_height(rep, centre, start_rpm=hover, record=False) is not None

    def ball_step(self, rep: int, hover: float) -> None:
        """M4's ball_step: the ball floats, then the blower runs a little faster and a little slower
        than the hover speed, so the ball rises and falls about BALL_TRAVEL_MM around the centre."""
        for size in BALL_STEP_SIZES:
            if not self._centre(rep, hover):
                self.log(f"ball_step {size}: ball not near {BALL_CENTRE_MM} mm, skipped")
                continue
            hi, lo = int(hover * (1 + size)), int(hover * (1 - size))
            c = BALL_CENTRE_MM
            self.new_run("ball_step")
            self.trace(rep, f"ball_step_{size}", int(hover), 0.6)
            self.trace(rep, f"ball_step_{size}", hi, BALL_LEG_MAX_S, until=lambda h: h >= c + BALL_TRAVEL_MM)
            self.trace(rep, f"ball_step_{size}", lo, 2 * BALL_LEG_MAX_S, until=lambda h: h <= c - BALL_TRAVEL_MM)
            self.trace(rep, f"ball_step_{size}", hi, BALL_LEG_MAX_S, until=lambda h: h >= c)
            self.trace(rep, f"ball_step_{size}", int(hover), 0.4)

    def top_assist(self, rep: int, hover: float) -> None:
        """M4's top_assist: the bottom blower slightly below hover (the ball sinks slowly), then the top
        blower at each assist level until the ball has risen ASSIST_RISE_MM."""
        bottom = int(hover * (1 - ASSIST_SINK))
        for lvl in TOP_LEVELS[1:]:
            if not self._centre(rep, hover, BALL_CENTRE_MM - 100):
                self.log(f"top_assist {lvl}: ball not near {BALL_CENTRE_MM - 100} mm, skipped")
                continue
            start = BALL_CENTRE_MM - 100
            self.new_run("top_assist")
            self.trace(rep, f"top_assist_{lvl}", bottom, 1.0)
            self.trace(rep, f"top_assist_{lvl}", bottom, ASSIST_RISE_MAX_S, top=lvl,
                       until=lambda h: h >= start + ASSIST_RISE_MM)
            self.trace(rep, f"top_assist_{lvl}", bottom, 1.0)

    # ---- plans

    def run_blower(self) -> None:
        for rep in range(1, REPEATS + 1):
            self.log(f"repetition {rep}/{REPEATS}: speed curve, sweep, spin-up, steps, top levels")
            self.speed_curve(rep)
            self.speed_sweep(rep)
            self.spinup(rep)
            self.steps(rep)
            self.top_levels(rep)
        self.stop()

    def run_ball(self) -> None:
        self.with_ball = True
        for rep in range(1, REPEATS + 1):
            self.log(f"repetition {rep}/{REPEATS}: hover, ball steps, top assist")
            found = self.hover(rep)
            hover = found.get(BALL_CENTRE_MM)
            if hover is None:
                self.log(f"repetition {rep}: no hover speed at {BALL_CENTRE_MM} mm, ball tests skipped")
                continue
            self.ball_step(rep, hover)
            self.top_assist(rep, hover)
        self.stop(3.0)

    def run_all(self, with_hover: bool) -> None:
        """Both plans in one go (the ball plan only when M2's heights come in)."""
        self.run_blower()
        if with_hover:
            self.run_ball()


def _settle_ms(tr: list, target: float, t0: int, band: float = 0.02) -> int:
    last_out = 0
    for r in tr:
        if abs(r[4] - target) > band * target:
            last_out = r[2] - t0
    return last_out


# ---------------------------------------------------------------- dataset

def _read_contract(out: Path) -> list[list[str]]:
    p = out / CONTRACT_FILE
    if not p.exists():
        return []
    with open(p, newline="", encoding="utf-8") as fh:
        return list(csv.reader(fh))[1:]


def last_run(out: Path) -> int:
    """Highest run number already in the folder's dataset.csv (0 if none)."""
    return max((int(r[2]) for r in _read_contract(out) if len(r) > 2 and r[2].isdigit()), default=0)


def write(rows: dict, out: Path, meta: dict, contract: list | None = None, append: bool = False) -> Path:
    """Writes the dataset folder. With append=True (the ball plan after the blower plan) the
    summaries and dataset.csv of the folder are kept and the new rows added to them."""
    out.mkdir(parents=True, exist_ok=True)
    for name, header in DATASET.items():
        new_rows = rows.get(name, [])
        p = out / name
        if append and p.exists():
            if new_rows:
                with open(p, "a", newline="", encoding="utf-8") as fh:
                    csv.writer(fh).writerows(new_rows)
            continue
        with open(p, "w", newline="", encoding="utf-8") as fh:
            w = csv.writer(fh)
            w.writerow(header)
            w.writerows(new_rows)
    old = _read_contract(out) if append else []
    with open(out / CONTRACT_FILE, "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(CONTRACT_COLUMNS)
        w.writerows(old)
        w.writerows(contract or [])
    if append and (out / "meta.json").exists():
        old_meta = json.loads((out / "meta.json").read_text(encoding="utf-8"))
        meta = {**old_meta, **meta, "plans": sorted(set(old_meta.get("plans", [])) | set(meta.get("plans", [])))}
    (out / "meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    return out


def validate_contract(path: Path) -> list[str]:
    """dataset.csv against the shared contract (its own validator when the repository has it)."""
    p = path / CONTRACT_FILE
    if not p.exists():
        return [f"{CONTRACT_FILE} missing"]
    text = p.read_text(encoding="utf-8")
    errs = []
    if CONTRACT_PY.exists():
        sys.path.insert(0, str(CONTRACT_PY))
        try:
            from ultrasonik_contract import files as contract_files
            errs += [f"{CONTRACT_FILE}: {e}" for e in contract_files.validate_dataset_text(text)[:20]]
        finally:
            sys.path.remove(str(CONTRACT_PY))
    rows = list(csv.reader(text.splitlines()))
    if not rows or rows[0] != CONTRACT_COLUMNS:
        return errs + [f"{CONTRACT_FILE}: header {rows[0] if rows else None}, expected {CONTRACT_COLUMNS}"]
    runs: dict[int, str] = {}
    for i, r in enumerate(rows[1:], 2):
        if len(r) != len(CONTRACT_COLUMNS):
            errs.append(f"{CONTRACT_FILE} line {i}: {len(r)} fields")
            continue
        run, test = int(r[2]), r[1]
        if runs.setdefault(run, test) != test:
            errs.append(f"{CONTRACT_FILE} line {i}: run {run} mixes tests {runs[run]!r} and {test!r}")
        if (r[3] == "") == (r[5] == ""):
            errs.append(f"{CONTRACT_FILE} line {i}: exactly one of cmd_rpm and direct_pwm_pm must be set")
        if (r[10] == "") != (r[11] == "0"):
            errs.append(f"{CONTRACT_FILE} line {i}: height_mm and height_valid disagree")
    return errs[:50]


def validate(path: Path) -> list[str]:
    """Checks a dataset folder (dataset.csv and the summaries of the plans that ran); returns the problems."""
    errs = []
    meta_p = path / "meta.json"
    if not meta_p.exists():
        return ["meta.json missing"]
    meta = json.loads(meta_p.read_text(encoding="utf-8"))
    if meta.get("format") != FORMAT_VERSION:
        errs.append(f"meta.json: format {meta.get('format')!r}, expected {FORMAT_VERSION!r}")
    plans = set(meta.get("plans", ["blower"]))
    errs += validate_contract(path)
    data = {}
    for name, header in DATASET.items():
        p = path / name
        if not p.exists():
            errs.append(f"{name} missing")
            continue
        with open(p, newline="", encoding="utf-8") as fh:
            rows = list(csv.reader(fh))
        if not rows or rows[0] != header:
            errs.append(f"{name}: header {rows[0] if rows else None}, expected {header}")
            continue
        data[name] = [dict(zip(header, r)) for r in rows[1:]]
        for i, r in enumerate(rows[1:], 2):
            if len(r) != len(header):
                errs.append(f"{name} line {i}: {len(r)} fields, expected {len(header)}")
    if errs:
        return errs

    def reps(name):
        return {int(r["rep"]) for r in data[name]}

    tests = {r[1] for r in _read_contract(path)}
    if "ball" in plans:
        if reps("hover.csv") != set(range(1, REPEATS + 1)):
            errs.append("hover.csv: three repetitions expected when hover was measured")
        for t in ("hover", "ball_step", "top_assist"):
            if t not in tests:
                errs.append(f"{CONTRACT_FILE}: no {t} run (ball plan)")
    if "blower" not in plans:
        return errs
    for t in ("speed_curve", "speed_sweep", "spin_up", "speed_step", "top_levels"):
        if t not in tests:
            errs.append(f"{CONTRACT_FILE}: no {t} run")
    for name in BLOWER_FILES:
        if reps(name) != set(range(1, REPEATS + 1)):
            errs.append(f"{name}: repetitions {sorted(reps(name))}, expected 1..{REPEATS}")
    for rep in range(1, REPEATS + 1):
        curve = sorted((int(r["power_pm"]), float(r["rpm_mean"])) for r in data["speed_curve.csv"] if int(r["rep"]) == rep)
        if [p for p, _ in curve] != CURVE_POWERS:
            errs.append(f"speed_curve.csv rep {rep}: powers {[p for p, _ in curve]}")
        if any(b[1] < a[1] for a, b in zip(curve, curve[1:])):
            errs.append(f"speed_curve.csv rep {rep}: speed not increasing with power")
        if any(not 0 <= rpm <= 1.5 * RPM_MAX for _, rpm in curve):   # sanity bound, not a limit
            errs.append(f"speed_curve.csv rep {rep}: speed out of range")
        pcts = sorted(int(r["target_pct"]) for r in data["spinup.csv"] if int(r["rep"]) == rep)
        if pcts != sorted(SPINUP_PCT):
            errs.append(f"spinup.csv rep {rep}: targets {pcts}")
        for r in data["spinup.csv"]:
            if int(r["rep"]) == rep and r["first_pulse_ms"] == "":
                errs.append(f"spinup.csv rep {rep} {r['target_pct']} %: the blower never turned")
            if int(r["rep"]) == rep and r["t90_ms"] == "" and r["fault"] == "none":
                errs.append(f"spinup.csv rep {rep} {r['target_pct']} %: no t90 and no reason")
        if len([r for r in data["steps.csv"] if int(r["rep"]) == rep]) != len(STEPS):
            errs.append(f"steps.csv rep {rep}: {len(STEPS)} steps expected")
        lv = sorted(int(r["level"]) for r in data["top_levels.csv"] if int(r["rep"]) == rep)
        if lv != list(TOP_LEVELS):
            errs.append(f"top_levels.csv rep {rep}: levels {lv}")
    if not data["step_traces.csv"]:
        errs.append("step_traces.csv: empty")
    return errs


def plots(path: Path) -> list[str]:
    os.environ.setdefault("MPLBACKEND", "Agg")
    import matplotlib.pyplot as plt

    def load(name):
        with open(path / name, newline="", encoding="utf-8") as fh:
            return list(csv.DictReader(fh))

    made = []
    contract = list(csv.DictReader(open(path / CONTRACT_FILE, newline="", encoding="utf-8")))
    ball = [r for r in contract if r["test"] in ("ball_step", "top_assist")]
    if ball:
        fig, ax = plt.subplots(figsize=(8, 4))
        for run in sorted({int(r["run"]) for r in ball}):
            rr = [r for r in ball if int(r["run"]) == run and r["height_mm"] != ""]
            ax.plot([int(r["t_ms"]) / 1000 for r in rr], [float(r["height_mm"]) for r in rr], lw=1,
                    color="tab:blue" if rr and rr[0]["test"] == "ball_step" else "tab:green")
        ax.set_xlabel("s from the start of the run")
        ax.set_ylabel("ball height, mm")
        ax.set_title("ball plan: ball_step (blue), top_assist (green)", fontsize=10)
        ax.grid(alpha=0.3)
        fig.tight_layout()
        fig.savefig(path / "ball_runs.png", dpi=110)
        plt.close(fig)
        made.append("ball_runs.png")
    if not load("speed_curve.csv"):
        return made
    fig, ax = plt.subplots(figsize=(6, 4))
    for rep in range(1, REPEATS + 1):
        rows = [r for r in load("speed_curve.csv") if int(r["rep"]) == rep]
        ax.plot([int(r["power_pm"]) / 10 for r in rows], [float(r["rpm_mean"]) for r in rows], "o-", label=f"rep {rep}")
    ax.set_xlabel("bottom power, %")
    ax.set_ylabel("speed, rpm")
    ax.set_title("speed curve (bench mode)", fontsize=10)
    ax.grid(alpha=0.3)
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(path / "speed_curve.png", dpi=110)
    plt.close(fig)
    made.append("speed_curve.png")

    traces = load("step_traces.csv")
    fig, axes = plt.subplots(1, len(STEPS), figsize=(14, 3.5), sharey=False)
    for ax, (a, b) in zip(axes, STEPS):
        for rep in range(1, REPEATS + 1):
            tr = [r for r in traces if r["test"] == f"step_{a}_{b}" and int(r["rep"]) == rep]
            if tr:
                t0 = int(tr[0]["t_ms"])
                ax.plot([int(r["t_ms"]) - t0 for r in tr], [int(r["rpm"]) for r in tr], label=f"rep {rep}")
        ax.axhline(RPM_MAX * b / 100, color="0.5", ls="--", lw=1)
        ax.set_title(f"step {a} -> {b} %", fontsize=9)
        ax.set_xlabel("ms")
        ax.grid(alpha=0.3)
    axes[0].set_ylabel("rpm")
    axes[0].legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(path / "steps.png", dpi=110)
    plt.close(fig)
    made.append("steps.png")

    fig, ax = plt.subplots(figsize=(6, 4))
    for pct in SPINUP_PCT:
        tr = [r for r in traces if r["test"] == f"spinup_{pct}" and int(r["rep"]) == 1]
        if tr:
            t0 = int(tr[0]["t_ms"])
            ax.plot([int(r["t_ms"]) - t0 for r in tr], [int(r["rpm"]) for r in tr], label=f"{pct} %")
    ax.set_xlabel("ms after enable")
    ax.set_ylabel("rpm")
    ax.set_title("spin-up from standstill (rep 1)", fontsize=10)
    ax.grid(alpha=0.3)
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(path / "spinup.png", dpi=110)
    plt.close(fig)
    made.append("spinup.png")
    return made


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="M1 characterization tool (plays M3)")
    ap.add_argument("--port", help="serial port of the board (default: the virtual board)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--heights", type=int, help="UDP port for M2's height messages (rig only)")
    ap.add_argument("--plan", choices=("blower", "ball", "all"),
                    help="blower: no ball in the tube; ball: ball in the tube and --heights (adds to --out); "
                         "default: blower, or all with --heights")
    ap.add_argument("--gain", type=float, default=1.0, help="virtual board: blower model error factor")
    ap.add_argument("--out", type=Path, help="dataset folder (default reports/generated/dataset_<time>)")
    ap.add_argument("--validate", type=Path, help="only check an existing dataset folder")
    ap.add_argument("--no-plots", action="store_true")
    a = ap.parse_args(argv)
    if a.validate:
        errs = validate(a.validate)
        print("\n".join(errs) if errs else f"{a.validate}: valid ({FORMAT_VERSION})")
        return 1 if errs else 0
    plan = a.plan or ("all" if a.heights else "blower")
    if plan in ("ball", "all") and not a.heights:
        ap.error("the ball plan needs M2's heights: --heights <udp port>")
    if plan == "ball" and not (a.out and (a.out / CONTRACT_FILE).exists()):
        ap.error("the ball plan adds to the folder of the blower plan: --out <that folder>")

    link = SerialBoard(a.port, a.baud) if a.port else VirtualBoard(gain=a.gain)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    out = a.out or MODULE / "reports" / "generated" / f"dataset_{stamp}"
    append = plan == "ball"
    t0 = time.monotonic()
    runner = Runner(link, Heights(a.heights), first_run=last_run(out) + 1 if append else 1)
    try:
        if plan in ("blower", "all"):
            runner.run_blower()
        if plan in ("ball", "all"):
            runner.run_ball()
    finally:
        link.close()
    plans = ["blower", "ball"] if plan == "all" else [plan]
    meta = {"format": FORMAT_VERSION, "created": stamp, "link": "serial " + a.port if a.port else "virtual board",
            "blower": "real" if a.port else f"simulated (gain {a.gain})", "repeats": REPEATS, "plans": plans,
            "hover": "measured" if "ball" in plans else "not measured (needs the rig and M2, R1.12)",
            "contract_file": CONTRACT_FILE,
            "system": f"{platform.system()} {platform.release()}", "rpm_max": RPM_MAX, "power_max_pm": POWER_MAX_PM,
            "pulses_per_rev": 2, f"run_s_{plan}": round(time.monotonic() - t0, 1)}
    write(runner.rows, out, meta, runner.contract, append=append)
    errs = validate(out)
    made = [] if a.no_plots else plots(out)
    print(f"dataset {out} ({round(time.monotonic() - t0, 1)} s, plan {plan}): "
          f"{'valid' if not errs else 'INVALID'}; plots {made}")
    for e in errs:
        print("  ", e)
    return 0 if not errs else 1


if __name__ == "__main__":
    raise SystemExit(main())

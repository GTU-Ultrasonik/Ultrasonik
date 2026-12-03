"""Characterization tool (Section 4.3, R1.11): plays M3, runs test plans unattended,
repeats every test three times and writes the dataset (CSV + plots) for M4 and M3.

    python tools/characterize.py                         # virtual board (simulated blower), fast
    python tools/characterize.py --port COM7             # real board, real time
    python tools/characterize.py --port COM7 --heights 5011   # + M2's heights over UDP (rig)
    python tools/characterize.py --validate reports/generated/dataset_<time>

Plans: speed curve (bench mode: direct power), spin-up at 30/60/100 %, speed steps,
top-blower levels; hover speeds at three heights need the ball and M2's heights and
are only run on the rig (`--heights`). The dataset format is PROVISIONAL (M5 owns the
contract): files and columns are listed in DATASET below and checked by validate().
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

from m1link import FAULTS, POWER_MAX_PM, RPM_MAX, M3Player, SerialBoard, VirtualBoard  # noqa: E402

MODULE = Path(__file__).resolve().parents[1]
FORMAT_VERSION = "m1-dataset/0.1 (provisional)"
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


class Heights:
    """Optional: M2's height messages over UDP (JSON), latest value with its receive time."""

    def __init__(self, port: int | None) -> None:
        self.h: float | None = None
        self.t = 0.0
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

    def now(self) -> float | str:
        return round(self.h, 1) if self.h is not None and time.monotonic() - self.t < 0.2 else ""


class Runner:
    def __init__(self, link, heights: Heights, log=print) -> None:
        self.m3 = M3Player(link)
        self.heights = heights
        self.log = log
        self.rows = {k: [] for k in DATASET}

    def ensure_armed(self) -> None:
        s = self.m3.last
        if s is None or s.state not in (1, 2):
            if not self.m3.rearm():
                raise RuntimeError(f"blower controller does not arm (last state {s and s.state_name})")

    def stop(self, seconds: float = 1.5) -> None:
        """Bottom off and let it coast down, armed."""
        self.ensure_armed()
        self.m3.hold(0, seconds)

    def trace(self, rep: int, test: str, rpm: int, seconds: float, top: int = 0, bench: bool = False) -> list:
        out = []
        for s in self.m3.hold(rpm, seconds, top, bench):
            row = [rep, test, int(round(s.t_s * 1000)), rpm, s.rpm, s.bottom_pm, s.top_pm, s.state, self.heights.now()]
            out.append(row)
            self.rows["step_traces.csv"].append(row)
            if s.state == 3:
                raise RuntimeError(f"fault during {test}: {FAULTS.get(s.fault, s.fault)}")
        return out

    # ---- plans

    def speed_curve(self, rep: int) -> None:
        self.stop()
        for pm in CURVE_POWERS:
            self.ensure_armed()
            tr = self.trace(rep, f"curve_{pm}", pm, 1.5, bench=True)
            tail = [r[4] for r in tr if r[2] >= tr[-1][2] - 500]
            mean = sum(tail) / len(tail)
            std = (sum((x - mean) ** 2 for x in tail) / len(tail)) ** 0.5
            self.rows["speed_curve.csv"].append([rep, pm, round(mean, 1), round(std, 1), len(tail)])

    def spinup(self, rep: int) -> None:
        for pct in SPINUP_PCT:
            self.stop(3.0)                                     # from standstill
            target = int(RPM_MAX * pct / 100)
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
        self.trace(rep, "top_pre", RPM_MAX // 2, 1.5)
        for lvl in TOP_LEVELS:
            tr = self.trace(rep, f"top_{lvl}", RPM_MAX // 2, 1.0, top=lvl)
            last = tr[-1]
            self.rows["top_levels.csv"].append([rep, lvl, last[6], last[4], last[8]])

    def hover(self, rep: int, targets_mm=(250, 500, 750)) -> None:
        """Rig only: raise the speed slowly until M2 sees the ball at each height."""
        for h in targets_mm:
            self.stop(3.0)
            rpm, found = 1500, []
            while rpm <= RPM_MAX and not found:
                for s in self.m3.hold(rpm, 0.5):
                    hh = self.heights.now()
                    if hh != "" and abs(hh - h) < 20:
                        found.append(s.rpm)
                rpm += 50
            if found:
                m = sum(found) / len(found)
                spread = (max(found) - min(found)) / m * 100
                self.rows["hover.csv"].append([rep, h, round(m, 1), round(spread, 2)])

    def run_all(self, with_hover: bool) -> None:
        for rep in range(1, REPEATS + 1):
            self.log(f"repetition {rep}/{REPEATS}: speed curve, spin-up, steps, top levels"
                     f"{', hover' if with_hover else ''}")
            self.speed_curve(rep)
            self.spinup(rep)
            self.steps(rep)
            self.top_levels(rep)
            if with_hover:
                self.hover(rep)
        self.stop()


def _settle_ms(tr: list, target: float, t0: int, band: float = 0.02) -> int:
    last_out = 0
    for r in tr:
        if abs(r[4] - target) > band * target:
            last_out = r[2] - t0
    return last_out


# ---------------------------------------------------------------- dataset

def write(rows: dict, out: Path, meta: dict) -> Path:
    out.mkdir(parents=True, exist_ok=True)
    for name, header in DATASET.items():
        with open(out / name, "w", newline="", encoding="utf-8") as fh:
            w = csv.writer(fh)
            w.writerow(header)
            w.writerows(rows.get(name, []))
    (out / "meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    return out


def validate(path: Path) -> list[str]:
    """Checks a dataset folder against the (provisional) format; returns the problems found."""
    errs = []
    meta_p = path / "meta.json"
    if not meta_p.exists():
        return ["meta.json missing"]
    meta = json.loads(meta_p.read_text(encoding="utf-8"))
    if meta.get("format") != FORMAT_VERSION:
        errs.append(f"meta.json: format {meta.get('format')!r}, expected {FORMAT_VERSION!r}")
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

    for name in ("speed_curve.csv", "spinup.csv", "steps.csv", "top_levels.csv"):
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
    if meta.get("hover") == "measured" and reps("hover.csv") != set(range(1, REPEATS + 1)):
        errs.append("hover.csv: three repetitions expected when hover was measured")
    return errs


def plots(path: Path) -> list[str]:
    os.environ.setdefault("MPLBACKEND", "Agg")
    import matplotlib.pyplot as plt

    def load(name):
        with open(path / name, newline="", encoding="utf-8") as fh:
            return list(csv.DictReader(fh))

    made = []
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
    ap.add_argument("--gain", type=float, default=1.0, help="virtual board: blower model error factor")
    ap.add_argument("--out", type=Path, help="dataset folder (default reports/generated/dataset_<time>)")
    ap.add_argument("--validate", type=Path, help="only check an existing dataset folder")
    ap.add_argument("--no-plots", action="store_true")
    a = ap.parse_args(argv)
    if a.validate:
        errs = validate(a.validate)
        print("\n".join(errs) if errs else f"{a.validate}: valid ({FORMAT_VERSION})")
        return 1 if errs else 0

    link = SerialBoard(a.port, a.baud) if a.port else VirtualBoard(gain=a.gain)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    out = a.out or MODULE / "reports" / "generated" / f"dataset_{stamp}"
    t0 = time.monotonic()
    runner = Runner(link, Heights(a.heights))
    try:
        runner.run_all(with_hover=bool(a.heights))
    finally:
        link.close()
    meta = {"format": FORMAT_VERSION, "created": stamp, "link": "serial " + a.port if a.port else "virtual board",
            "blower": "real" if a.port else f"simulated (gain {a.gain})", "repeats": REPEATS,
            "hover": "measured" if a.heights else "not measured (needs the rig and M2, R1.12)",
            "system": f"{platform.system()} {platform.release()}", "rpm_max": RPM_MAX, "power_max_pm": POWER_MAX_PM,
            "pulses_per_rev": 2, "run_s": round(time.monotonic() - t0, 1)}
    write(runner.rows, out, meta)
    errs = validate(out)
    made = [] if a.no_plots else plots(out)
    print(f"dataset {out} ({meta['run_s']} s): {'valid' if not errs else 'INVALID'}; plots {made}")
    for e in errs:
        print("  ", e)
    return 0 if not errs else 1


if __name__ == "__main__":
    raise SystemExit(main())

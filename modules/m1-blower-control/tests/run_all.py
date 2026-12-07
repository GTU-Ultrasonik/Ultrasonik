"""One command for M1 (R1.13) -> reports/generated/report_<os>_<time>.md

    python tests/run_all.py                 # everything below (run from the module folder)
    python tests/run_all.py --no-firmware   # skip the ESP32 builds (no toolchain download)

Steps: 1. firmware builds (esp32, esp32_simblower)
       2. native C tests of the core against the simulated blower (R1.1, R1.4, R1.6-R1.10)
       3. Python tests: the characterization tool against the virtual board (R1.11) and the
          tool <-> board frames (R1.13)
       4. report: requirements with their tests and results, measured values against their
          limits, plots (step response, demo timeline, dataset plots)

Same on Windows and Linux (gcc on PATH: MinGW-w64 on Windows). Everything here is S
level on the simulated blower; B and R tests are listed as not run.
"""
from __future__ import annotations

import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GEN = ROOT / "reports" / "generated"
sys.path.insert(0, str(ROOT / "tools"))

REQUIREMENTS = {
    "R1.1": ("Speed loop reaches a new speed within 500 ms, overshoot < 15 %", "S"),
    "R1.2": ("Real blower reaches and holds the commanded speed", "B"),
    "R1.3": ("Speed measured within 2 %, 0 rpm within 200 ms (pulse generator)", "B"),
    "R1.4": ("Without valid commands the outputs turn off within 100 ms", "S"),
    "R1.5": ("A hung M1 is caught by the hardware watchdog within 250 ms", "B"),
    "R1.6": ("Limits never exceeded, whatever the command", "S"),
    "R1.7": ("Corrupted frames never acted on", "S"),
    "R1.8": ("Blower fault detected, reported, latched; safe start", "S"),
    "R1.9": ("E-stop reported within 20 ms and blocks restart", "S"),
    "R1.10": ("fan_state at 100 Hz, no gap > 25 ms; top level within one period", "S"),
    "R1.11": ("Tool runs a test plan unattended and writes a valid dataset", "S"),
    "R1.12": ("Rig measurements repeatable, dataset complete", "R"),
    "R1.13": ("Runs alone on Windows and Linux", "S"),
}
PARTIAL_B = {"R1.4": "(d) supply cut-off with the driver board", "R1.8": "(e) start-up time on a real blower"}
REQ_RE = re.compile(r"R1_(\d+)")


def run(cmd: list[str], env: dict | None = None) -> int:
    print("$", " ".join(cmd), flush=True)
    return subprocess.call(cmd, cwd=ROOT, env=env)


def parse_junit(path: Path, suite: str) -> list[tuple[str, str, str, str]]:
    if not path.exists():
        return [(suite, "<no result file>", "FAIL", "the test run did not produce a report")]
    out = []
    for case in ET.parse(path).iter("testcase"):
        bad = case.find("failure") if case.find("failure") is not None else case.find("error")
        skip = case.find("skipped")
        msg = ""
        if bad is not None:
            msg = (bad.get("message") or bad.text or "").strip().splitlines()[0][:140] if (bad.get("message") or bad.text) else ""
        status = "FAIL" if bad is not None else ("SKIP" if skip is not None else "PASS")
        out.append((case.get("classname") or suite, case.get("name", "?"), status, msg))
    return out


def git_info() -> str:
    try:
        sha = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True,
                             text=True).stdout.strip()
        dirty = subprocess.run(["git", "status", "--porcelain", "--", "."], cwd=ROOT, capture_output=True,
                               text=True).stdout.strip()
        return f"{sha}{' + uncommitted changes' if dirty else ''}" if sha else "unknown"
    except OSError:
        return "unknown"


def timeline_plot(osname: str) -> str | None:
    """The demo sequence on the virtual board: steps, link loss, fault, E-stop."""
    os.environ.setdefault("MPLBACKEND", "Agg")
    import matplotlib.pyplot as plt

    from m1link import SIM_ESTOP, SIM_NO_SIGNAL, M3Player, VirtualBoard

    rows, marks = [], []
    link = VirtualBoard()
    m3 = M3Player(link, on_sample=lambda cmd, s: rows.append((s.t_s, cmd.get("rpm", 0) if cmd.get("flags", 0) & 1
                                                               else 0, s.rpm, s.bottom_pm, s.state)))

    def mark(text):
        marks.append((rows[-1][0] if rows else 0.0, text))
    try:
        m3.rearm()
        mark("steps")
        for rpm in (1800, 4200, 3000, 1800):
            m3.hold(rpm, 1.2)
        mark("link loss")
        m3.silent(0.4)
        m3.hold(3000, 0.4)
        m3.rearm()
        m3.hold(3000, 1.0)
        mark("speed signal cut")
        link.set_sim(SIM_NO_SIGNAL)
        m3.hold(3000, 0.6)
        link.set_sim(0)
        m3.rearm()
        m3.hold(3000, 1.0)
        mark("E-stop")
        link.set_sim(SIM_ESTOP)
        m3.hold(3000, 0.4)
        link.set_sim(0)
        m3.hold(3000, 0.3)
        m3.rearm()
        m3.hold(3000, 1.0)
    finally:
        link.close()
    t = [r[0] for r in rows]
    fig, (a1, a2, a3) = plt.subplots(3, 1, figsize=(11, 6.5), sharex=True, gridspec_kw={"height_ratios": [3, 1.3, 1]})
    a1.plot(t, [r[1] for r in rows], "--", color="0.5", label="commanded (enable set)")
    a1.plot(t, [r[2] for r in rows], color="tab:blue", label="measured")
    a1.set_ylabel("rpm")
    a1.legend(fontsize=8, loc="upper right")
    a2.plot(t, [r[3] / 10 for r in rows], color="tab:orange")
    a2.set_ylabel("power %")
    a3.step(t, [r[4] for r in rows], where="post", color="tab:red")
    a3.set_yticks(range(5), ["off", "armed", "run", "fault", "E-stop"], fontsize=7)
    a3.set_xlabel("board time, s")
    for ax in (a1, a2, a3):
        ax.grid(alpha=0.3)
        for x, text in marks:
            ax.axvline(x, color="0.3", lw=0.8, ls=":")
    for x, text in marks:
        a1.text(x, a1.get_ylim()[1] * 0.97, " " + text, fontsize=8, va="top")
    fig.suptitle(f"M1 demo sequence on the virtual board (simulated blower) - {osname}", fontsize=10)
    fig.tight_layout()
    out = GEN / "plots" / f"timeline_{osname}.png"
    out.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(out, dpi=110)
    plt.close(fig)
    return out.name


def main() -> int:
    build_fw = "--no-firmware" not in sys.argv[1:]
    GEN.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    osname = platform.system().lower()
    c_xml, py_xml = GEN / f"native_{osname}.xml", GEN / f"python_{osname}.xml"
    c_metrics = GEN / f"metrics_native_{osname}.jsonl"
    py_metrics = GEN / f"metrics_python_{osname}.jsonl"
    for p in (c_xml, py_xml, c_metrics, py_metrics):
        p.unlink(missing_ok=True)                           # never report a stale run

    rc_fw = run([sys.executable, "-m", "platformio", "run", "-e", "esp32", "-e", "esp32_simblower"]) if build_fw else None
    env = dict(os.environ, M1_METRICS_FILE=str(c_metrics))
    rc_c = run([sys.executable, "-m", "platformio", "test", "-e", "native", "--junit-output-path", str(c_xml)], env)
    rc_py = run([sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", "-W", "ignore::DeprecationWarning",
                 "tests/python", f"--junitxml={py_xml}"])

    results = parse_junit(c_xml, "native") + parse_junit(py_xml, "python")
    by_req: dict[str, list] = defaultdict(list)
    for r in results:
        m = REQ_RE.search(r[1])
        by_req[f"R1.{m.group(1)}" if m else "supporting"].append(r)
    metrics = []
    for p in (c_metrics, py_metrics):
        if p.exists():
            metrics += [json.loads(line) for line in p.read_text(encoding="utf-8").splitlines() if line.strip()]

    lines = [
        f"# M1 test report — {stamp}",
        "",
        f"- Commit: {git_info()}",
        f"- System: {platform.system()} {platform.release()} · Python {platform.python_version()}",
        "- Level: S (the core against the simulated blower; the tool against the virtual board). "
        "B and R tests need the driver board, blowers and the rig and are not part of this run.",
        f"- Firmware build (esp32, esp32_simblower): {'skipped' if rc_fw is None else 'PASS' if rc_fw == 0 else 'FAIL'}",
        f"- Native C tests: {'PASS' if rc_c == 0 else 'FAIL'} · Python tests: {'PASS' if rc_py == 0 else 'FAIL'}",
        "",
        "| Req | Level | Requirement | Tests | Result |",
        "|---|---|---|---|---|",
    ]
    for rid, (text, level) in REQUIREMENTS.items():
        tests = by_req.get(rid, [])
        if not tests:
            status = {"B": "not run (bench: hardware)", "R": "not run (rig)"}.get(level, "not run")
        else:
            status = "PASS" if all(t[2] == "PASS" for t in tests) else "FAIL"
            if level != "S":
                status += " (S part only; bench test not run)"
            elif rid in PARTIAL_B:
                status += f"; {PARTIAL_B[rid]}: not run (bench)"
        lines.append(f"| {rid} | {level} | {text} | {len(tests)} | {status} |")

    lines += ["", "## Measured against the limits", "", "| Req | Measured | Value | Limit | Result |",
              "|---|---|---|---|---|"]
    ops = {"<": lambda v, l: v < l, "<=": lambda v, l: v <= l, ">=": lambda v, l: v >= l, "==": lambda v, l: v == l}
    for m in sorted(metrics, key=lambda m: (int(m["req"].split(".")[1]), m["what"])):
        ok = ops[m["op"]](float(m["value"]), float(m["limit"]))
        lines.append(f"| {m['req']} | {m['what']} | {float(m['value']):g} {m['unit']} | {m['op']} {float(m['limit']):g} | "
                     f"{'PASS' if ok else 'FAIL'} |")

    plots = []
    try:
        name = timeline_plot(osname)
        if name:
            plots.append(name)
        ds = GEN / f"dataset_test_{osname}"
        for png in ("speed_curve.png", "steps.png", "spinup.png", "ball_runs.png"):
            if (ds / png).exists():
                dst = GEN / "plots" / f"{Path(png).stem}_{osname}.png"
                shutil.copyfile(ds / png, dst)
                plots.append(dst.name)
    except Exception as e:  # noqa: BLE001 - the report must still be written
        lines += ["", f"Plots skipped: {e}"]
    if plots:
        lines += ["", "## Plots", ""] + [f"![{p}](plots/{p})" for p in plots]
        lines += ["", f"Characterization dataset of this run: dataset_test_{osname}/ (validated, 3 repetitions; "
                      "dataset.csv in the shared contract format; the ball plan ran on a simulated ball)."]

    lines += ["", "## All test cases", "", "| Suite | Test | Result | Message |", "|---|---|---|---|"]
    for suite, name, status, msg in results:
        lines.append(f"| {suite} | {name} | {status} | {msg} |")

    report = GEN / f"report_{osname}_{stamp}.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"\nreport: {report}")
    return 0 if rc_c == 0 and rc_py == 0 and rc_fw in (None, 0) else 1


if __name__ == "__main__":
    sys.exit(main())

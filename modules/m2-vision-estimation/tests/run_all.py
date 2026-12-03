"""One command for M2 (R2.13) -> reports/generated/report_<os>_<time>.md

    python tests/run_all.py            # from the module folder, same on Windows and Linux

Runs every software test on the synthetic video sets (pytest, tests/), then
writes the report: commit and environment, every M2 requirement with its tests
and result, each measured value against its limit, and the raw-against-filtered
plots (reports/generated/plots/). Test names carry the requirement ID
(test_R2_8_... -> R2.8). Everything here is S level; the bench tests that need
the camera (R2.1, R2.3) are listed as not run.
"""
from __future__ import annotations

import json
import os
import platform
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GEN = ROOT / "reports" / "generated"

REQUIREMENTS = {
    "R2.1": ("At least 60 fps with manual exposure; camera delay measured", "B"),
    "R2.2": ("Every frame processed in time; only the newest frame used", "S"),
    "R2.3": ("Heights accurate on the rig (calibration rod, 10 mm)", "B"),
    "R2.4": ("Heights accurate on a moving ball (< 5 mm RMS)", "S"),
    "R2.5": ("Filtered height much smoother than raw (< half the spread)", "S"),
    "R2.6": ("Robust to light, glare and the LED display", "S"),
    "R2.7": ("Physically impossible readings always rejected", "S"),
    "R2.8": ("Short gaps bridged, long gaps reported", "S"),
    "R2.9": ("Moved camera, no ball or low frame rate -> invalid", "S"),
    "R2.10": ("Camera delay compensated (lag < 15 ms)", "S"),
    "R2.11": ("Settings change live and are confirmed (ack < 200 ms)", "S"),
    "R2.12": ("A failure never sends wrong data; restart < 2 s", "S"),
    "R2.13": ("Runs alone on Windows and Linux", "S"),
}
REQ_RE = re.compile(r"R2_(\d+)")


def git_info() -> str:
    try:
        sha = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True,
                             text=True).stdout.strip()
        dirty = subprocess.run(["git", "status", "--porcelain", "--", "."], cwd=ROOT, capture_output=True,
                               text=True).stdout.strip()
        return f"{sha}{' + uncommitted changes' if dirty else ''}" if sha else "unknown"
    except OSError:
        return "unknown"


def parse_junit(path: Path) -> list[tuple[str, str, str, str]]:
    """(file, test, PASS/FAIL/SKIP, message)"""
    if not path.exists():
        return [("?", "<no result file>", "FAIL", "pytest did not produce a report")]
    out = []
    for case in ET.parse(path).iter("testcase"):
        bad = case.find("failure") if case.find("failure") is not None else case.find("error")
        skip = case.find("skipped")
        if bad is not None:
            status, msg = "FAIL", (bad.get("message") or bad.text or "").strip().splitlines()[0][:140]
        elif skip is not None:
            status, msg = "SKIP", (skip.get("message") or "").strip()[:140]
        else:
            status, msg = "PASS", ""
        out.append(((case.get("classname") or "").split(".")[-1], case.get("name", "?"), status, msg))
    return out


def make_plots(osname: str) -> list[str]:
    os.environ.setdefault("MPLBACKEND", "Agg")
    import matplotlib.pyplot as plt
    import numpy as np

    series = GEN / "series"
    plots = GEN / "plots"
    plots.mkdir(parents=True, exist_ok=True)
    made = []

    def load(name):
        p = series / f"{name}.npz"
        return dict(np.load(p)) if p.exists() else None

    def trace(name, title, extra=None, xlim=None):
        d = load(name)
        if d is None:
            return
        fig, ax = plt.subplots(figsize=(10, 4))
        ax.plot(d["t"], d["truth"], color="0.65", lw=3, label="true height")
        ax.plot(d["t"], d["raw"], ".", ms=2.5, color="tab:orange", label="raw")
        ax.plot(d["t"], d["filt"], color="tab:blue", lw=1.2, label="filtered")
        if "bridged" in d and d["bridged"].any():
            b = d["bridged"].astype(bool)
            ax.plot(d["t"][b], d["filt"][b], "o", mfc="none", color="tab:red", ms=5, label="bridged")
        if extra:
            extra(ax, d)
        if xlim:
            ax.set_xlim(*xlim)
        ax.set_xlabel("capture time, s")
        ax.set_ylabel("height, mm")
        ax.set_title(f"{title} - synthetic - {osname}", fontsize=10)
        ax.grid(alpha=0.3)
        ax.legend(fontsize=8, loc="best")
        fig.tight_layout()
        out = plots / f"{name}_{osname}.png"
        fig.savefig(out, dpi=110)
        plt.close(fig)
        made.append(out.name)

    trace("R2_4_wave", "R2.4 wave +-150 mm, 0.5 Hz: raw vs filtered", xlim=(1, 7))
    trace("R2_4_step", "R2.4 step 300 -> 500 mm: raw vs filtered", xlim=(2, 8))
    trace("R2_5_still", "R2.5 still ball, extra noise: raw vs filtered", xlim=(1, 4))
    trace("R2_6_wave", "R2.6 wave with glare and LED flicker", xlim=(1, 7))
    trace("R2_7_wave", "R2.7 200 impossible readings injected (rejected)", xlim=(1, 6))

    def dropped(ax, d):
        t, dr = d["t"], d["dropped"].astype(bool)
        for i in np.flatnonzero(dr & ~np.r_[False, dr[:-1]]):
            j = i
            while j + 1 < len(dr) and dr[j + 1]:
                j += 1
            ax.axvspan(t[i], t[j], color="tab:red", alpha=0.12, lw=0)
    trace("R2_8_wave", "R2.8 gaps of 1..20 frames (shaded) on a 0.5 Hz wave", dropped, xlim=(1, 9))
    trace("R2_8_hold", "R2.8 gaps of 1..20 frames (shaded), still ball", dropped, xlim=(1, 9))

    def uncomp(ax, d):
        ax.plot(d["t"], d["filt_uncomp"], "--", color="tab:green", lw=1, label="filtered, no delay compensation")
    trace("R2_10_delay", "R2.10 40 ms camera delay: compensated vs not", uncomp, xlim=(2, 4))

    d = load("R2_2_newest_frame")
    if d is not None:
        fig, (a1, a2) = plt.subplots(1, 2, figsize=(10, 3.5))
        a1.hist(d["proc_ms"], bins=60, color="tab:blue")
        a1.axvline(10, color="tab:red", ls="--", label="limit 10 ms")
        a1.set_xlabel("processing time per frame, ms")
        a1.legend(fontsize=8)
        a2.hist(d["age_ms"], bins=60, color="tab:purple")
        a2.axvline(8.33, color="tab:red", ls="--", label="one frame period")
        a2.set_xlabel("wait from arrival to processing, ms")
        a2.legend(fontsize=8)
        fig.suptitle(f"R2.2 120 fps feed, processing slowed on purpose - {osname}", fontsize=10)
        fig.tight_layout()
        out = plots / f"R2_2_newest_frame_{osname}.png"
        fig.savefig(out, dpi=110)
        plt.close(fig)
        made.append(out.name)
    return made


def main() -> int:
    GEN.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    osname = platform.system().lower()
    xml = GEN / f"pytest_{osname}.xml"
    xml.unlink(missing_ok=True)
    cmd = [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", "tests", f"--junitxml={xml}"]
    print("$", " ".join(cmd), flush=True)
    rc = subprocess.call(cmd, cwd=ROOT)

    results = parse_junit(xml)
    by_req: dict[str, list] = defaultdict(list)
    for r in results:
        m = REQ_RE.search(r[1]) or REQ_RE.search(r[0])
        by_req[f"R2.{m.group(1)}" if m else "contract"].append(r)
    mpath = GEN / f"metrics_{osname}.json"
    metrics = json.loads(mpath.read_text(encoding="utf-8")) if mpath.exists() else []

    import cv2
    import numpy as np

    lines = [
        f"# M2 test report — {stamp}",
        "",
        f"- Commit: {git_info()}",
        f"- System: {platform.system()} {platform.release()} · Python {platform.python_version()} · "
        f"OpenCV {cv2.__version__} · NumPy {np.__version__}",
        "- Level: S (software, synthetic videos with known ball positions). B tests need the camera and are "
        "not part of this run.",
        "- Data: synthetic videos made by `src/m2vision/synth.py` (pinhole camera 0.8 m from the tube, marks every "
        "100 mm, 23 mm parallax, sensor noise, MJPG compression, motion blur, 30 ms camera delay unless stated). "
        "Results are simulated, not measured on the rig.",
        f"- Tests: {'PASS' if rc == 0 else 'FAIL'} ({sum(r[2] == 'PASS' for r in results)} passed, "
        f"{sum(r[2] == 'FAIL' for r in results)} failed, {sum(r[2] == 'SKIP' for r in results)} skipped)",
        "",
        "| Req | Level | Requirement | Tests | Result |",
        "|---|---|---|---|---|",
    ]
    for rid, (text, level) in REQUIREMENTS.items():
        tests = [t for t in by_req.get(rid, []) if t[2] != "SKIP"]
        if not tests:
            status = "not run (bench test, needs the camera)" if level == "B" else "not run"
        else:
            status = "PASS" if all(t[2] == "PASS" for t in tests) else "FAIL"
            skipped = [t for t in by_req.get(rid, []) if t[2] == "SKIP"]
            if skipped:
                status += f" (S part; {len(skipped)} bench test not run)"
        lines.append(f"| {rid} | {level} | {text} | {len(tests)} | {status} |")

    lines += ["", "## Measured against the limits", "", "| Req | Measured | Value | Limit | Result |",
              "|---|---|---|---|---|"]
    for m in sorted(metrics, key=lambda m: (int(m["req"].split(".")[1]), m["what"])):
        note = f" ({m['note']})" if m.get("note") else ""
        lines.append(f"| {m['req']} | {m['what']}{note} | {m['value']:g} {m['unit']} | {m['op']} {m['limit']:g} | "
                     f"{'PASS' if m['pass'] else 'FAIL'} |")

    try:
        plots = make_plots(osname)
        lines += ["", "## Plots", ""] + [f"![{p}](plots/{p})" for p in plots]
    except Exception as e:  # noqa: BLE001 - the report must still be written
        lines += ["", f"Plots skipped: {e}"]

    lines += ["", "## All test cases", "", "| File | Test | Result | Message |", "|---|---|---|---|"]
    for f, name, status, msg in results:
        lines.append(f"| {f} | {name} | {status} | {msg} |")

    report = GEN / f"report_{osname}_{stamp}.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"\nreport: {report}")
    return 0 if rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

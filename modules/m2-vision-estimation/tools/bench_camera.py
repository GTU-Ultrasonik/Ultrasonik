"""Bench tests with the real camera (B level): R2.1 frame rate and R2.3 calibration rod.

    python tools/bench_camera.py fps --seconds 300      # T2.1: 5 min, average >= 60 fps, no second < 55 fps
    python tools/bench_camera.py rod                    # T2.3: ball on the rod at known heights, each within 10 mm

Uses the same settings, camera profile and processing as the program. Writes
reports/generated/bench_<test>_<os>_<time>.md. The LED camera-delay test
(T2.1, second half) needs the LED board and is not part of this tool yet.
"""
from __future__ import annotations

import argparse
import platform
import sys
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from m2vision import config  # noqa: E402
from m2vision.capture import CameraSource  # noqa: E402
from m2vision.pipeline import VisionCore, load_calibration  # noqa: E402


def open_camera(cfg):
    cam = cfg["camera"]
    prof = config.load_camera_profile(cam.get("profile", "auto"))
    src = CameraSource(cam["index"], cam["width"], cam["height"], cam["fps"], prof)
    print(f"camera {cam['index']} via {src.backend}; profile settings (wanted, accepted, read back): {src.applied}")
    return src, prof


def write_report(name: str, lines: list[str]) -> Path:
    gen = ROOT / "reports" / "generated"
    gen.mkdir(parents=True, exist_ok=True)
    out = gen / f"bench_{name}_{platform.system().lower()}_{time.strftime('%Y-%m-%d_%H-%M-%S')}.md"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return out


def bench_fps(cfg, seconds: float) -> int:
    src, prof = open_camera(cfg)
    core = VisionCore(cfg, calibration=load_calibration(cfg))
    times, proc = [], []
    t_end = time.monotonic() + seconds
    try:
        while time.monotonic() < t_end:
            f = src.read()
            if f is None:
                break
            t0 = time.perf_counter()
            core.process(f)
            proc.append((time.perf_counter() - t0) * 1000)
            times.append(f.t_s)
    finally:
        src.close()
    t = np.array(times)
    per_s = np.bincount((t - t[0]).astype(int))[:-1] if len(t) > 1 else np.array([0])
    avg = (len(t) - 1) / (t[-1] - t[0]) if len(t) > 1 else 0.0
    ok = avg >= 60.0 and per_s.min() >= 55
    lines = [f"# M2 bench T2.1 — frame rate, {seconds:.0f} s", "",
             f"- System: {platform.system()} {platform.release()}; profile: {prof}",
             f"- Average {avg:.2f} fps (>= 60), lowest one-second count {per_s.min()} (>= 55): "
             f"**{'PASS' if ok else 'FAIL'}**",
             f"- Processing time p95 {np.percentile(proc, 95):.2f} ms, max {max(proc):.2f} ms",
             f"- Frames {len(t)}; invalid reasons: {dict((k, v) for k, v in core.stats.items() if k.startswith('invalid'))}",
             "- Camera delay (LED test): not run by this tool."]
    print("\n".join(lines))
    print(f"report: {write_report('fps', lines)}")
    return 0 if ok else 1


def bench_rod(cfg) -> int:
    src, _ = open_camera(cfg)
    cal = load_calibration(cfg)
    if cal is None:
        print("no calibration: run `python tools/m2.py calibrate` first")
        return 1
    core = VisionCore(cfg, calibration=cal)
    rows = []
    try:
        while True:
            s = input("ball on the rod at which height in mm (empty = done)? ").strip()
            if not s:
                break
            want = float(s)
            vals = []
            t_end = time.monotonic() + 2.0
            while time.monotonic() < t_end:
                m = core.process(src.read())
                if m.raw_valid:
                    vals.append(m.raw_mm)
            got = float(np.median(vals)) if vals else float("nan")
            rows.append((want, got, len(vals)))
            print(f"  measured {got:.1f} mm ({len(vals)} valid frames), error {got - want:+.1f} mm")
    finally:
        src.close()
    ok = len(rows) >= 10 and all(abs(g - w) <= 10.0 for w, g, _ in rows)
    lines = ["# M2 bench T2.3 — calibration rod", "", "| Height mm | Measured mm | Error mm | Frames |",
             "|---|---|---|---|"] + [f"| {w:.0f} | {g:.1f} | {g - w:+.1f} | {n} |" for w, g, n in rows] + \
            ["", f"Ten heights, each within 10 mm: **{'PASS' if ok else 'FAIL'}**"]
    print(f"report: {write_report('rod', lines)}")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("test", choices=["fps", "rod"])
    ap.add_argument("--seconds", type=float, default=300.0)
    ap.add_argument("--config")
    a = ap.parse_args()
    cfg = config.load_config(a.config)
    return bench_fps(cfg, a.seconds) if a.test == "fps" else bench_rod(cfg)


if __name__ == "__main__":
    raise SystemExit(main())

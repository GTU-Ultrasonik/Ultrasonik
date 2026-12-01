"""Custom virtual scenarios; exploratory evidence, not official acceptance."""
from __future__ import annotations
import argparse
import json
import math
import subprocess
import sys
import uuid
from datetime import datetime
from pathlib import Path
from verification import extract_json

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "reports/generated"
SCENARIOS = ("hold", "step", "targets", "commands", "camera_loss", "bridged_only",
             "repeated_frame", "m2_restart", "m1_fault", "estop", "fan_state_lost")
FIELDS = {
    "target": ("Target / centre (mm)", 500, 100, 900),
    "duration": ("Duration (s)", 35, 1, 600),
    "settle": ("Measure / step at (s)", 15, 0, 590),
    "noise-mm": ("Noise (mm)", 5, 0, 100),
    "drop": ("Dropped frames (fraction)", 0.05, 0, 1),
    "model-scale": ("Model scale", 1.0, 0.1, 3),
    "seed": ("Random seed", 21, 0, 2147483647),
    "step-from": ("Step start (mm)", 300, 100, 900),
    "step-to": ("Step end (mm)", 500, 100, 900),
    "move-at": ("Move to step start (s)", 4, 0, 590),
    "amp": ("Wave amplitude (mm)", 100, 0, 400),
    "freq": ("Wave frequency (Hz)", 0.2, 0.01, 2),
    "max-delay": ("Maximum network delay (s)", 0.15, 0, 2),
    "fault-at": ("Fault at (s)", 10, 2, 590),
}


def active_fields(scenario):
    if scenario not in SCENARIOS:
        raise ValueError("Unknown scenario")
    keys = ["target", "duration", "settle", "noise-mm", "drop", "model-scale", "seed"]
    if scenario == "step":
        keys += ["step-from", "step-to", "move-at"]
    if scenario == "targets":
        keys += ["amp", "freq", "max-delay"]
    if scenario in SCENARIOS[4:]:
        keys += ["fault-at"]
    return keys


def validate(scenario, values):
    keys = active_fields(scenario)
    if set(values) - set(keys):
        raise ValueError("Unexpected parameter for this scenario")
    result = {}
    for key in keys:
        label, default, lo, hi = FIELDS[key]
        try:
            v = float(values.get(key, default))
        except (TypeError, ValueError):
            raise ValueError(f"{label}: enter a number") from None
        if not math.isfinite(v) or not lo <= v <= hi:
            raise ValueError(f"{label}: expected {lo:g} to {hi:g}")
        if key == "seed" and not v.is_integer():
            raise ValueError("Seed must be an integer")
        result[key] = int(v) if key == "seed" else v
    if result["settle"] >= result["duration"]:
        raise ValueError("Measurement start must precede test end")
    if scenario == "step" and not result["move-at"] < result["settle"]:
        raise ValueError("Move time must precede step time")
    if scenario == "targets" and (result["target"] - result["amp"] < 100 or result["target"] + result["amp"] > 900):
        raise ValueError("Wave must remain within exploratory 100–900 mm range")
    if scenario in SCENARIOS[4:] and result["fault-at"] + 3 >= result["duration"]:
        raise ValueError("Leave more than 3 seconds for fault recovery")
    if scenario == "commands" and result["settle"] + 2 >= result["duration"]:
        raise ValueError("Leave more than 2 seconds for command responses")
    return result


def command(binary, scenario, values):
    options = validate(scenario, values)
    return [sys.executable, str(ROOT / "standins/hil/hil_sim.py"),
            "--virtual", str(Path(binary).resolve()), "--scenario", scenario,
            *[item for k, v in options.items() for item in ("--" + k, str(v))]]


def run(binary, scenario, values):
    options = validate(scenario, values)
    cmd = command(binary, scenario, options)
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / f"custom_virtual_{scenario}_{datetime.now():%Y-%m-%d_%H-%M-%S}_{uuid.uuid4().hex[:8]}.json"
    evidence = {"source": "Virtual board", "kind": "custom exploration (not acceptance)",
                "scenario": scenario, "inputs": options, "command": cmd}
    for name, args in (("commit", ["git", "rev-parse", "HEAD"]),
                       ("working_tree", ["git", "status", "--porcelain", "--", "."])):
        try:
            evidence[name] = subprocess.check_output(args, cwd=ROOT, text=True).strip()
        except (OSError, subprocess.CalledProcessError):
            evidence[name] = "unknown"
    rc = 1
    try:
        proc = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                              encoding="utf-8", errors="replace", timeout=300)
        if proc.returncode:
            raise RuntimeError(proc.stderr[-2000:] or proc.stdout[-2000:])
        result = extract_json(proc.stdout)
        if result.get("mode") != "virtual" or result.get("scenario") != scenario:
            raise ValueError("Unexpected simulator result")
        evidence["measurements"] = result
        evidence["execution"] = "completed (not a PASS verdict)"
        sys.path.insert(0, str(ROOT / "standins/hil"))
        import matplotlib
        matplotlib.use("Agg")
        import live_plot
        trace = Path(result["log"])
        if not trace.is_absolute():
            trace = ROOT / trace
        if not trace.is_file():
            raise FileNotFoundError(trace)
        live_plot.save_png(trace, path.with_suffix(".png"), f"Custom virtual test: {scenario}")
        evidence["plot"] = str(path.with_suffix(".png"))
        rc = 0
    except Exception as exc:
        evidence["execution"] = "failed"
        evidence["error"] = str(exc)
    path.write_text(json.dumps(evidence, indent=2, ensure_ascii=False), encoding="utf-8")
    lines = ["# M3 custom virtual test", "", "**Exploratory result; not official acceptance evidence.**",
             "", f"- Scenario: {scenario}", f"- Execution: {evidence['execution']}",
             f"- Commit: {evidence.get('commit')}", f"- Working tree: {evidence.get('working_tree') or 'clean'}",
             "", "## Inputs", "", "| Input | Value |", "|---|---|"]
    lines += [f"| {k} | {v} |" for k, v in options.items()]
    lines += ["", "## Outputs (simulated)", "", "| Metric | Value |", "|---|---|"]
    measured = evidence.get("measurements", {})
    for k in ("final_state", "mean_err_mm", "p2p_mm", "overshoot_mm", "settle_s",
              "target_err_max_mm", "fault_after_ms", "off_after_loss_ms", "fault_cause",
              "last_real_to_disable_ms", "last_fan_state_to_disable_ms", "in_fault_until_reset",
              "unexpected_reenable", "fan_cmds", "crc_errors"):
        lines.append(f"| {k} | {measured.get(k) if measured.get(k) is not None else 'N/A'} |")
    for k in ("log", "fan_timing_log"):
        if measured.get(k):
            lines.append(f"- {k}: {measured[k]}")
    for k in ("plot", "error"):
        if k in evidence:
            lines.append(f"- {k}: {evidence[k]}")
    path.with_suffix(".md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(path.with_suffix(".md").read_text(encoding="utf-8"), flush=True)
    print(f"Evidence: {path}", flush=True)
    return rc


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path)
    ap.add_argument("--scenario", choices=SCENARIOS, default="hold")
    for k, (label, default, _, _) in FIELDS.items():
        ap.add_argument("--" + k, dest=k, default=None, help=f"{label} (default {default})")
    args = vars(ap.parse_args())
    binary, scenario = args.pop("binary"), args.pop("scenario")
    try:
        return run(binary, scenario, {k: v for k, v in args.items() if v is not None})
    except ValueError as exc:
        ap.error(str(exc))


if __name__ == "__main__":
    sys.exit(main())

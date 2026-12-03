"""One command for M3 (R3.13) -> reports/generated/report_<os>_<time>.md

    python tests/run_all.py                 # everything below (run from the module folder)
    python tests/run_all.py --no-firmware   # skip the ESP32 build (no toolchain download)

Steps: 1. firmware build (esp32, esp32_simball)
       2. native C tests, including the closed-loop simulation (test_ctrl: R3.8, R3.9, R3.11)
       3. Python tests: HIL simulator against the virtual board, over the same serial
          frames and UDP JSON as the real board (R3.7, R3.10, R3.13)

Same on Windows and Linux. Test names carry the requirement ID
(test_R3_5b_... -> R3.5), so the report lists every M3 requirement with its
tests, pass/fail, and the ones not covered yet. It also records the commit and
environment, the HIL measurements against their limits, and (with matplotlib)
one plot per HIL scenario in reports/generated/plots/.

Everything here is S level on the virtual board: tests that need the real board
(R3.3) or the rig (R3.12) are reported as not run.
"""
from __future__ import annotations

import json
import math
import os
import platform
import re
import subprocess
import sys
import time
import uuid
import xml.etree.ElementTree as ET
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPORTS = ROOT / "reports" / "generated"

REQUIREMENTS = {
    "R3.1": ("PID computes exactly as designed", "S"),
    "R3.2": ("States and reset sequence as in the table", "S"),
    "R3.3": ("Every height used within 5 ms with Wi-Fi active (HIL)", "S"),
    "R3.4": ("fan_cmd at least every 10 ms, new sequence number", "S"),
    "R3.5": ("Fault within 200 ms without a new real measurement", "S"),
    "R3.6": ("Raw fallback without jump; at most 5 bridged", "S"),
    "R3.7": ("Targets played on time despite network delay", "S"),
    "R3.8": ("Holds and moves the simulated ball", "S"),
    "R3.9": ("Gains robust to +-30 % model error and bad data", "S"),
    "R3.10": ("Commands checked; safety limits locked; game only in game mode", "S"),
    "R3.11": ("M1 fault / fan_state lost / E-stop -> fault; stuck-ball warning", "S"),
    "R3.12": ("Holds the real ball", "R"),
    "R3.13": ("Runs alone on Windows and Linux", "S"),
}
REQ_RE = re.compile(r"R(\d)_(\d+)")


def run(cmd: list[str], cwd: Path, env=None) -> int:
    print("$", " ".join(cmd), flush=True)
    return subprocess.call(cmd, cwd=cwd, env=env)


def parse_junit(path: Path, suite: str) -> list[tuple[str, str, bool, str]]:
    if not path.exists():
        return [(suite, "<no result file>", False, "test run did not produce a report")]
    out = []
    try:
        report = ET.parse(path).getroot()
        cases = list(report.iter("testcase"))
        if report.tag not in ("testsuite", "testsuites"):
            raise ValueError("not a JUnit report")
        for suite_node in (report, *report.findall(".//testsuite")):
            if any(int(suite_node.get(k, "0")) != 0 for k in ("errors", "failures", "skipped")):
                out.append((suite, "<non-passing summary>", False, suite_node.get("name", suite)))
            count = suite_node.get("tests")
            if count is not None and int(count) != sum(1 for _ in suite_node.iter("testcase")):
                raise ValueError("JUnit case count does not match the summary")
    except (ET.ParseError, OSError, ValueError) as exc:
        return [(suite, "<invalid report>", False, str(exc))]
    if not cases:
        return [(suite, "<empty report>", False, "no test cases")]
    for case in cases:
        fail = case.find("failure") if case.find("failure") is not None else case.find("error")
        skipped = case.find("skipped") is not None
        status = case.get("status", "passed")
        msg = ((fail.get("message") or fail.text or "test failed").strip().splitlines() or ["test failed"])[0][:120] if fail is not None else ("test skipped" if skipped else "")
        out.append((case.get("classname") or suite, case.get("name", "?"),
                    fail is None and not skipped and status.casefold() == "passed" and bool(case.get("name")),
                    msg or (status if status.casefold() != "passed" else "")))
    return out


# requirement, scenario, value key, limit, comparison, unit  (limits from T3.x, Section 6)
HIL_CHECKS = [
    ("R3.5", "camera_loss", "fault_after_ms", 200.0, "<=", "ms to Fault, no new real height"),
    ("R3.6", "bridged_only", "fault_after_ms", 200.0, "<=", "ms to Fault, bridged heights only"),
    ("R3.7", "targets", "target_err_max_mm", 5.0, "<=", "mm, board target vs sent, delay <= 150 ms"),
    ("R3.8", "step", "overshoot_mm", 50.0, "<", "mm overshoot, 30 -> 50 cm step"),
    ("R3.8", "step", "settle_s", 4.0, "<=", "s settled within +-2 cm"),
    ("R3.8", "step", "mean_err_mm", 20.0, "<=", "mm mean error after the step"),
    ("R3.8", "step", "p2p_mm", 30.0, "<=", "mm oscillation after the step"),
    ("R3.9", "hold_bad_data", "mean_err_mm", 30.0, "<=", "mm mean error, 5 mm noise, 5 % drops"),
    ("R3.9", "hold_bad_data", "p2p_mm", 50.0, "<=", "mm oscillation, 5 mm noise, 5 % drops"),
    ("R3.11", "m1_fault", "fault_after_ms", 100.0, "<=", "ms to Fault after an M1 fault"),
    ("R3.11", "estop", "fault_after_ms", 100.0, "<=", "ms to Fault after the E-stop"),
    ("R3.11", "fan_state_lost", "fault_after_ms", 100.0, "<=", "ms to Fault, fan_state lost"),
]


def measurement_pass(value, limit, op):
    if type(value) not in (int, float) or value < 0 or (type(value) is float and not math.isfinite(value)):
        return False
    return value <= limit if op == "<=" else value < limit


def software_pass(rc_c, rc_py, rc_fw, results, hil_res):
    scenarios = {"hold_bad_data": "hold", "start_and_status": "hold"}
    final_states = {"game": "Idle"}  # the game ends with a hit, which stops the blowers
    required = {row[1] for row in HIL_CHECKS} | {"start_and_status", "commands"}
    return (rc_c == 0 and rc_py == 0 and rc_fw in (None, 0)
            and bool(results) and all(row[2] for row in results)
            and required.issubset(hil_res)
            and all(r.get("mode") == "virtual" and r.get("scenario") == scenarios.get(name, name)
                    and r.get("final_state") == final_states.get(name, "Run")
                    and type(r.get("crc_errors")) is int and r["crc_errors"] == 0
                    and (name != "game" or (r.get("game") or {}).get("pass") is True)
                    for name, r in hil_res.items())
            and all(measurement_pass((hil_res.get(scen) or {}).get(key), limit, op)
                    for _, scen, key, limit, op, _ in HIL_CHECKS))


def git_info() -> str:
    try:
        sha = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, text=True).strip()
        dirty = subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT, text=True).strip()
        return f"{sha}{' + uncommitted changes' if dirty else ''}"
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def main() -> int:
    started = time.perf_counter()
    build_fw = "--no-firmware" not in sys.argv[1:]
    REPORTS.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S") + "_" + uuid.uuid4().hex[:8]
    osname = platform.system().lower()
    evidence_dir = REPORTS / f"run_{osname}_{stamp}"
    evidence_dir.mkdir()
    c_xml = evidence_dir / f"native_{osname}.xml"
    py_xml = evidence_dir / f"python_{osname}.xml"

    rc_fw = None
    if build_fw:
        rc_fw = run([sys.executable, "-m", "platformio", "run", "-e", "esp32", "-e", "esp32_simball"], ROOT)
    rc_c = run([sys.executable, "-m", "platformio", "test", "-e", "native",
                "--junit-output-path", str(c_xml)], ROOT)
    rc_py = run([sys.executable, "-m", "pytest", "-q", "tests/python", f"--junitxml={py_xml}"], ROOT,
                env={**os.environ, "M3_HIL_REPORT_DIR": str(evidence_dir)})

    results = parse_junit(c_xml, "native") + parse_junit(py_xml, "python")
    by_req: dict[str, list] = defaultdict(list)
    for r in results:
        m = REQ_RE.search(r[1])
        by_req[f"R{m.group(1)}.{m.group(2)}" if m else "other"].append(r)

    version = git_info()
    lines = [
        f"# M3 test report — {stamp}",
        "",
        f"- Commit: {version}",
        f"- System: {platform.system()} {platform.release()} · Python {platform.python_version()}",
        "- Level: S (software and virtual board). B and R tests are not part of this run.",
        f"- Firmware build (esp32, esp32_simball): "
        f"{'skipped' if rc_fw is None else 'PASS' if rc_fw == 0 else 'FAIL'}",
        f"- Test process exit codes: native C {rc_c}, Python {rc_py}",
        f"- Run evidence directory: `{evidence_dir.name}/` (JUnit, simulator JSON, CSV traces and plots)",
        "",
        "| Req | Level | Requirement | Test cases | Test case result |",
        "|---|---|---|---|---|",
    ]
    for rid, (text, level) in REQUIREMENTS.items():
        tests = by_req.get(rid, [])
        if not tests:
            status = {"R3.3": "not run (ESP32 HIL)", "R3.12": "not run (rig)"}.get(rid, "no test evidence")
        else:
            status = "PASS" if all(t[2] for t in tests) else "FAIL"
        lines.append(f"| {rid} | {level} | {text} | {len(tests)} | {status} |")

    hil = evidence_dir / f"hil_virtual_{osname}.json"
    hil_res = {}
    if hil.exists():
        try:
            candidate = json.loads(hil.read_text(encoding="utf-8"))
            if not isinstance(candidate, dict) or not all(isinstance(r, dict) for r in candidate.values()):
                raise ValueError("invalid HIL report structure")
            hil_res = candidate
        except (ValueError, OSError) as exc:
            lines += ["", f"FAIL: invalid HIL evidence: {exc}"]
    if hil_res:
        lines += ["", "## HIL simulator, virtual board", "",
                  "| Scenario | Board state | Mean error mm | Peak-to-peak mm | Overshoot mm | Settled s "
                  "| Target vs sent max mm | Fault after ms | Cause | Fault until Reset | Acks | Status msgs "
                  "| Bad JSON | CRC errors |",
                  "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]

        def cell(v):
            return "-" if v is None else f"{v:.6g}" if isinstance(v, float) else v

        for name, r in hil_res.items():
            lines.append(f"| {name} | {cell(r.get('final_state'))} | {cell(r.get('mean_err_mm'))} | {cell(r.get('p2p_mm'))} | "
                         f"{cell(r.get('overshoot_mm'))} | {cell(r.get('settle_s'))} | "
                         f"{cell(r.get('target_err_max_mm'))} | {cell(r.get('fault_after_ms'))} | "
                         f"{cell(r.get('fault_cause'))} | {cell(r.get('in_fault_until_reset'))} | "
                         f"{len(r['acks']) if isinstance(r.get('acks'), list) else '-'} | "
                         f"{cell(r.get('status_msgs'))} | {cell(r.get('bad_json'))} | {cell(r.get('crc_errors'))} |")
        lines += ["", "Mean error in the targets scenario is the ball's tracking error without "
                  "feed-forward (M4's job, R4.7); T3.7 is the target column."]

        lines += ["", "## Measured against the limits (HIL, virtual board)", "",
                  "| Req | Scenario | Measured | Limit | Result |", "|---|---|---|---|---|"]
        for rid, scen, key, limit, op, what in HIL_CHECKS:
            v = (hil_res.get(scen) or {}).get(key)
            ok = measurement_pass(v, limit, op)
            lines.append(f"| {rid} | {scen} | {cell(v)} {what} | {op} {limit:g} | "
                         f"{'PASS' if ok else 'FAIL (missing)' if v is None else 'FAIL'} |")

        try:  # one plot per scenario; matplotlib is optional (demo only)
            os.environ.setdefault("MPLBACKEND", "Agg")
            sys.path.insert(0, str(ROOT / "standins" / "hil"))
            import live_plot

            plots = evidence_dir / "plots"
            plots.mkdir(exist_ok=True)
            lines += ["", "## Plots", ""]
            for name, r in hil_res.items():
                src = Path(r["log"]) if isinstance(r.get("log"), str) and r["log"] else None
                if src and src.is_file() and src.resolve().parent == evidence_dir:
                    png = plots / f"{name}_{osname}.png"
                    live_plot.save_png(src, png, f"M3 HIL - {name} - virtual board - {osname}")
                    lines.append(f"- {name}: [{png.name}]({png.relative_to(REPORTS).as_posix()})")
        except Exception as e:  # noqa: BLE001 - the report must still be written
            lines += ["", f"Plots skipped: {e}"]

    if not hil_res:
        lines += ["", "FAIL: required virtual HIL evidence missing."]
    trace_errors = []
    for name, result in hil_res.items():
        for key in ("log", "fan_timing_log"):
            value = result.get(key)
            try:
                trace = Path(value).resolve() if isinstance(value, str) and value else None
                if trace is None or trace.parent != evidence_dir or trace.suffix != ".csv":
                    raise ValueError("missing path or trace outside this run")
                with trace.open(encoding="utf-8") as stream:
                    if not stream.readline().startswith("t_s,") or not stream.readline().strip():
                        raise ValueError("missing CSV header or samples")
            except (OSError, ValueError) as exc:
                trace_errors.append(f"FAIL: {name} / {key}: {exc}")
    lines += ["", *trace_errors]
    passed = not trace_errors and software_pass(rc_c, rc_py, rc_fw, results, hil_res)
    lines += ["", f"**Software gate: {'PASS' if passed else 'FAIL'}** (physical board and rig excluded)."]
    lines += ["", "## All test cases", "", "| Suite | Test | Result | Message |", "|---|---|---|---|"]
    for suite, name, ok, msg in results:
        lines.append(f"| {suite} | {name} | {'PASS' if ok else 'FAIL'} | {msg} |")

    report = REPORTS / f"report_{osname}_{stamp}.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    manifest = report.with_suffix(".json")
    structured_checks = defaultdict(list)
    for rid, scenario, key, limit, op, units in HIL_CHECKS:
        value = hil_res.get(scenario, {}).get(key)
        structured_checks[scenario].append({
            "requirement": rid, "metric": key, "value": value, "limit": f"{op} {limit:g}",
            "caption": units,
            "result": "NOT RUN" if value is None else "PASS" if measurement_pass(value, limit, op) else "FAIL",
        })
    manifest.write_text(json.dumps({
        "kind": "software", "source": "Native software and virtual board",
        "commit": version.split()[0], "working_tree_dirty": None if version == "unknown" else " + " in version,
        "complete": True, "verdict": "PASS" if passed else "FAIL", "execution_seconds": time.perf_counter() - started,
        "inputs": {"Build ESP32 binaries": build_fw},
        "measurements": {"Native C exit code": rc_c, "Python exit code": rc_py, "Firmware build exit code": rc_fw},
        "report": str(report), "artifacts": [str(path) for path in (c_xml, py_xml, hil) if path.is_file()],
        "errors": trace_errors + ([] if hil_res else ["Required virtual HIL evidence missing"]),
        "runs": [{"name": name, "result": hil_res.get(name, {}), "checks": structured_checks[name]}
                 for name in sorted(hil_res.keys() | structured_checks.keys())],
    }, indent=2), encoding="utf-8")
    print(f"\nreport: {report}")
    print(f"Evidence: {manifest}", flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())

"""M5 single test command (R5.13), the same on Windows and Linux.

    python tests/run_all.py                 # everything, quick durations
    python tests/run_all.py --long          # the documented durations (10 min tests)
    python tests/run_all.py --no-browser    # skip the dashboard build and browser tests

Runs: contract tests in both languages (T5.1), native game tests, gateway / replay /
trace / game-board tests with mock modules, the dashboard build and its browser tests,
and the dashboard-to-ball trace on the recorded session. Writes
reports/generated/report_<os>_<time>.md with every requirement, its limit, the
measured value and pass/fail. Exit code 0 only when every part that ran passed.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

MODULE = Path(__file__).resolve().parents[1]
REPO = MODULE.parents[1]
DASH = MODULE / "src" / "dashboard"
WIN = platform.system() == "Windows"

REQUIREMENTS = {
    "R5.1": "C++ and Python encode and decode every message identically",
    "R5.2": "Bad datagrams never break the gateway",
    "R5.3": "Browsers get live data fast",
    "R5.4": "Commands reach the right module and are confirmed or shown unconfirmed",
    "R5.5": "Only one browser controls at a time; a silent module is shown offline",
    "R5.6": "Logging and replay reproduce a session and never reach the rig",
    "R5.7": "A gateway restart is harmless",
    "R5.8": "Every live parameter can be changed and its state is shown",
    "R5.9": "Graphs mark every change and export the data; the trace finds its events",
    "R5.10": "Every button press is counted exactly once",
    "R5.11": "Zone game: the ball counts as in the zone only inside the target zone, reported at once",
    "R5.12": "The game pauses when the ball height stops and resumes after",
    "R5.13": "M5 runs alone on Windows and Linux",
}


def sh(cmd: list[str], cwd: Path = MODULE, env: dict | None = None, timeout: float = 3600) -> tuple[int, str]:
    t0 = time.monotonic()
    print("$", " ".join(str(c) for c in cmd), flush=True)
    try:
        p = subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=timeout, shell=False)
        out = p.stdout + p.stderr
        code = p.returncode
    except (OSError, subprocess.TimeoutExpired) as exc:
        out, code = str(exc), 1
    print(out[-3000:], flush=True)
    print(f"-> exit {code} in {time.monotonic() - t0:.1f} s\n", flush=True)
    return code, out


def git(*args: str) -> str:
    try:
        return subprocess.run(["git", *args], cwd=REPO, capture_output=True, text=True).stdout.strip()
    except OSError:
        return "?"


def main() -> int:
    for stream in (sys.stdout, sys.stderr):  # Windows consoles default to cp1252 (no "→")
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--long", action="store_true", help="documented durations (10 min tests)")
    ap.add_argument("--no-browser", action="store_true")
    ap.add_argument("--no-native", action="store_true")
    ap.add_argument("--no-firmware", action="store_true", help="skip the game board firmware build")
    args = ap.parse_args()

    stamp = dt.datetime.now().strftime("%Y-%m-%d_%H-%M-%S")
    osname = "windows" if WIN else platform.system().lower()
    out_dir = MODULE / "reports" / "generated"
    out_dir.mkdir(parents=True, exist_ok=True)
    results_file = out_dir / f"results_{osname}_{stamp}.jsonl"
    env = dict(os.environ, M5_RESULTS=str(results_file), PYTHON=sys.executable)
    if args.long:
        env["M5_LONG"] = "1"
    parts: list[dict] = []

    def part(name: str, ok: bool | None, detail: str) -> None:
        parts.append({"part": name, "ok": ok, "detail": detail})

    def add(req: str, test: str, limit: str, value: str, ok: bool, note: str = "") -> None:
        with results_file.open("a", encoding="utf-8") as fh:
            fh.write(json.dumps({"req": req, "test": test, "limit": limit, "value": value, "pass": ok,
                                 "note": note}) + "\n")

    # 1. contract (T5.1)
    cj = out_dir / f"contract_{osname}_{stamp}.json"
    code, out = sh([sys.executable, REPO / "shared/contract/tests/run_tests.py", "--json", cj], cwd=REPO, env=env)
    detail = "; ".join(f"{r['part']}: {r['detail']}" for r in json.loads(cj.read_text())["results"]) if cj.exists() \
        else out[-200:]
    part("contract (Python + C++ + C99)", code == 0, detail)
    add("R5.1", "shared/contract/tests/run_tests.py", "all vectors equal in both languages; CRC 0x29B1; 1000 "
        "corrupted rejected; old/repeated ignored; new session accepted", detail, code == 0)

    # 2. native game tests
    if args.no_native:
        part("game native tests", None, "skipped (--no-native)")
    elif shutil.which("gcc") is None:
        part("game native tests", False, "gcc not on PATH")
    else:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / ("test_game.exe" if WIN else "test_game")
            code, out = sh(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-I", MODULE / "src/game/core",
                            "-I", REPO / "shared/contract/cpp", MODULE / "tests/native/test_game.c",
                            MODULE / "src/game/core/game_core.c", "-o", exe])
            if code == 0:
                code, out = sh([exe])
        for line in out.splitlines():
            if line.startswith("RESULT "):
                req, limit, value, verdict = line[7:].split("|")
                add(req, "tests/native/test_game.c", limit, value, verdict == "pass", "native, game core")
        last = [ln for ln in out.splitlines() if "checks" in ln]
        part("game native tests", code == 0, last[-1] if last else out[-200:])

    # 2b. game board firmware build (PlatformIO; the first build downloads the ESP32 toolchain)
    pio = shutil.which("pio") or shutil.which("platformio")
    if args.no_firmware:
        part("game board firmware build", None, "skipped (--no-firmware)")
    elif pio is None:
        part("game board firmware build", None, "not run: PlatformIO not installed (pip install platformio)")
    else:
        code, out = sh([pio, "run", "-d", MODULE / "src/game", "-e", "esp32", "-e", "esp32_solo"], timeout=1800)
        part("game board firmware build", code == 0, "esp32 and esp32_solo built" if code == 0 else out[-300:])

    # 3. Python tests: gateway, replay, trace, game board over frames
    code, out = sh([sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", "tests/python"], env=env)
    summary = [ln for ln in out.splitlines() if " passed" in ln or " failed" in ln or " error" in ln]
    part("python tests (gateway, replay, trace, game board)", code == 0, summary[-1] if summary else out[-200:])

    # 4. dashboard build + browser tests
    if args.no_browser:
        part("dashboard build and browser tests", None, "skipped (--no-browser)")
    elif shutil.which("npm") is None:
        part("dashboard build and browser tests", False, "npm not on PATH (Node.js 20+ needed)")
    else:
        npm = "npm.cmd" if WIN else "npm"
        npx = "npx.cmd" if WIN else "npx"
        code = 0
        if not (DASH / "node_modules").exists():
            code, out = sh([npm, "ci", "--no-audit", "--no-fund"], cwd=DASH, env=env)
        if code == 0:
            code, out = sh([npm, "run", "build"], cwd=DASH, env=env)
        build_ok = code == 0
        if build_ok:
            code, out = sh([npx, "playwright", "test", "--trace", "off"], cwd=DASH, env=env)
        tail = [ln for ln in out.splitlines() if "passed" in ln or "failed" in ln]
        part("dashboard build and browser tests", code == 0,
             (tail[-1].strip() if tail else out[-300:]) if build_ok else "build failed")

    # 5. dashboard-to-ball trace on the recorded session (R5.9 b, evidence plot)
    trace_dir = out_dir / "trace"
    code, out = sh([sys.executable, MODULE / "src/gateway/trace.py", MODULE / "fixtures/session_demo.jsonl",
                    "--param", "target_mm", "--out", trace_dir])
    add("R5.9", "src/gateway/trace.py on fixtures/session_demo.jsonl", "five events found in order",
        out.strip().splitlines()[-1] if out.strip() else "?", code == 0,
        "recorded session with a known change target_mm 500 → 300; see trace/ table and plot")
    part("trace on the recorded session", code == 0, "trace table and plot in reports/generated/trace/")

    # ---------------------------------------------------------------- report
    rows = []
    if results_file.exists():
        rows = [json.loads(ln) for ln in results_file.read_text(encoding="utf-8").splitlines() if ln.strip()]
    ran_all = all(p["ok"] is not None for p in parts)
    all_ok = all(p["ok"] in (True, None) for p in parts)
    by_req: dict[str, list[dict]] = {r: [] for r in REQUIREMENTS}
    for r in rows:
        by_req.setdefault(r["req"], []).append(r)
    r513 = all_ok and ran_all
    by_req["R5.13"].append({"test": "tests/run_all.py", "limit": "one command runs everything and writes the report",
                            "value": "all parts passed" if r513 else "see parts above", "pass": r513,
                            "note": f"{platform.system()} {platform.release()}; the other system in CI"})

    lines = [f"# M5 test report — {platform.system()} — {stamp}", "",
             f"- Commit: `{git('rev-parse', '--short', 'HEAD')}` on `{git('rev-parse', '--abbrev-ref', 'HEAD')}`"
             f"{' (uncommitted changes)' if git('status', '--porcelain') else ''}",
             f"- System: {platform.platform()}; Python {platform.python_version()}",
             f"- Durations: {'documented (--long)' if args.long else 'quick (R5.3 30 s, R5.9a 60 s; --long for 10 min)'}",
             "- All results are **simulated / stand-alone (S level)**: mock modules, recorded sessions and the virtual "
             "game board. No rig, no real module.", "",
             "## Parts", "", "| Part | Result | Detail |", "|---|---|---|"]
    for p in parts:
        res = "PASS" if p["ok"] else ("not run" if p["ok"] is None else "FAIL")
        lines.append(f"| {p['part']} | {res} | {str(p['detail']).replace('|', '/')[:300]} |")
    lines += ["", "## Requirements", "", "| ID | Requirement | Test | Limit | Measured | Result |",
              "|---|---|---|---|---|---|"]
    for req, title in REQUIREMENTS.items():
        items = by_req.get(req) or []
        if not items:
            lines.append(f"| {req} | {title} | — | — | not run | NOT RUN |")
            continue
        for i, it in enumerate(items):
            note = f" ({it['note']})" if it.get("note") else ""
            lines.append(f"| {req if i == 0 else ''} | {title if i == 0 else ''} | {it['test']} | "
                         f"{str(it['limit']).replace('|', '/')} | {str(it['value']).replace('|', '/')}{note} | "
                         f"{'PASS' if it['pass'] else 'FAIL'} |")
    lines += ["", "## Not covered here", "",
              "- B / R evidence: the game board with its LED display and buttons (needs the parts), and IT-07 on the "
              "real rig (R5.9 on the rig, issue #38).", ""]
    report = out_dir / f"report_{osname}_{stamp}.md"
    report.write_text("\n".join(lines), encoding="utf-8")
    print("\n".join(lines))
    print(f"\nreport: {report}")
    failed = [r for r in rows if not r["pass"]]
    return 0 if all_ok and not failed else 1


if __name__ == "__main__":
    sys.exit(main())

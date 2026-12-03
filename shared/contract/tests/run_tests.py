"""Single command for the contract tests (T5.1) on Windows and Linux.

    python shared/contract/tests/run_tests.py

Runs the Python tests, builds the C++ and C99 tests with g++/gcc from PATH
(MinGW-w64 on Windows) and runs them against the same vector file. Exit code 0
only when every part passes. --json FILE writes a machine-readable summary
(used by the M5 report).
"""
from __future__ import annotations

import argparse
import json
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent


def run(cmd: list[str], cwd: Path = HERE) -> tuple[int, str]:
    p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    return p.returncode, (p.stdout + p.stderr).strip()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", type=Path, help="write a summary here")
    args = ap.parse_args()
    results: list[dict] = []

    code, out = run([sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", str(HERE / "test_contract_py.py")])
    results.append({"part": "python", "ok": code == 0, "detail": out.splitlines()[-1] if out else ""})

    vectors = str(ROOT / "test_vectors" / "vectors.json")
    exe = ".exe" if platform.system() == "Windows" else ""
    with tempfile.TemporaryDirectory() as tmp:
        for part, compiler, src, std in (("cpp", "g++", "test_contract_cpp.cpp", "-std=c++17"),
                                         ("c99", "gcc", "test_contract_c.c", "-std=c99")):
            if shutil.which(compiler) is None:
                results.append({"part": part, "ok": False, "detail": f"{compiler} not on PATH"})
                continue
            binary = str(Path(tmp) / (part + exe))
            code, out = run([compiler, std, "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "cpp"),
                             str(HERE / src), "-o", binary])
            if code != 0:
                results.append({"part": part, "ok": False, "detail": "build failed: " + out[-400:]})
                continue
            code, out = run([binary, vectors])
            results.append({"part": part, "ok": code == 0, "detail": out.splitlines()[-1] if out else ""})

    for r in results:
        print(f"{'PASS' if r['ok'] else 'FAIL'}  contract/{r['part']}: {r['detail']}")
    ok = all(r["ok"] for r in results)
    if args.json:
        args.json.write_text(json.dumps({"ok": ok, "results": results}, indent=1), encoding="utf-8")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

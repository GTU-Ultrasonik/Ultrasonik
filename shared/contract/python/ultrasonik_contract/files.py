"""File formats handed between modules, and their validators.

* Session log (M5 gateway): JSON lines. Line 1 is a header
  {"log": "ultrasonik-session", "contract": "<version>", "started": "<YYYY-MM-DDTHH-MM-SS>"}.
  Every further line is {"rx": <gateway ms since start>, "dir": "in"|"out"|"note",
  "peer": "<m2|m3|m4|browser|gateway>", "msg": {...}}.
* Characterization dataset (M1 tool -> M4, M3): CSV with the columns in
  DATASET_COLUMNS; empty height cells mean "no height".
* Model parameter file (M4 -> M3 simulator): JSON
  {"model": "ultrasonik-plant", "version": 1, "coefficients": {name: number}, "source": "..."}.
"""
from __future__ import annotations

import csv
import io
import json
import math
import re
from pathlib import Path
from typing import Any, Iterable

from . import jsonmsg

LOG_KIND = "ultrasonik-session"
LOG_DIRS = ("in", "out", "note")
SAFE_NAME = re.compile(r"^[A-Za-z0-9_.-]+$")  # never characters Windows forbids

DATASET_COLUMNS = (
    "t_ms", "test", "run", "cmd_rpm", "top_level", "direct_pwm_pm",
    "rpm", "bottom_power_pm", "top_power_pm", "m1_state", "height_mm", "height_valid",
)
_DATASET_INT = {"t_ms", "run", "cmd_rpm", "top_level", "rpm", "bottom_power_pm", "top_power_pm", "m1_state",
                "height_valid"}

MODEL_KIND = "ultrasonik-plant"


def log_file_name(started: str) -> str:
    """'2026-12-04T14:30:05' -> 'session_2026-12-04_14-30-05.jsonl' (Windows-safe)."""
    name = "session_" + started.replace("T", "_").replace(":", "-") + ".jsonl"
    if not SAFE_NAME.match(name):
        raise ValueError(f"unsafe file name {name!r}")
    return name


def validate_log_lines(lines: Iterable[str], check_messages: bool = True) -> list[str]:
    problems: list[str] = []
    last_rx = -math.inf
    for n, line in enumerate(lines, 1):
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except ValueError:
            problems.append(f"line {n}: not json")
            continue
        if n == 1:
            if not isinstance(rec, dict) or rec.get("log") != LOG_KIND or "contract" not in rec:
                problems.append("line 1: missing session header")
            continue
        if not isinstance(rec, dict):
            problems.append(f"line {n}: not an object")
            continue
        rx = rec.get("rx")
        if not isinstance(rx, (int, float)) or isinstance(rx, bool):
            problems.append(f"line {n}: rx missing")
            continue
        if rx < last_rx:
            problems.append(f"line {n}: rx goes backwards")
        last_rx = rx
        if rec.get("dir") not in LOG_DIRS:
            problems.append(f"line {n}: dir must be one of {LOG_DIRS}")
        msg = rec.get("msg")
        if not isinstance(msg, dict):
            problems.append(f"line {n}: msg missing")
        elif check_messages and rec.get("dir") in ("in", "out") and rec.get("peer") != "browser":
            for p in jsonmsg.validate(msg):
                problems.append(f"line {n}: {p}")
    return problems


def validate_log(path: str | Path) -> list[str]:
    with open(path, encoding="utf-8") as fh:
        return validate_log_lines(fh)


def validate_dataset_text(text: str) -> list[str]:
    problems: list[str] = []
    reader = csv.DictReader(io.StringIO(text))
    if tuple(reader.fieldnames or ()) != DATASET_COLUMNS:
        return [f"header must be {','.join(DATASET_COLUMNS)}"]
    rows = 0
    last_t: dict[tuple[str, str], int] = {}
    for n, row in enumerate(reader, 2):
        rows += 1
        for col in DATASET_COLUMNS:
            v = row[col]
            if col == "test":
                if not v:
                    problems.append(f"row {n}: test empty")
                continue
            if v == "" and col in ("height_mm", "direct_pwm_pm", "cmd_rpm"):
                continue
            try:
                num = float(v)
            except ValueError:
                problems.append(f"row {n}: {col} not a number")
                continue
            if not math.isfinite(num) or (col in _DATASET_INT and num != int(num)):
                problems.append(f"row {n}: {col} bad value {v!r}")
        if row["top_level"] not in ("0", "1", "2", "3"):
            problems.append(f"row {n}: top_level must be 0..3")
        key = (row["test"], row["run"])
        try:
            t = int(row["t_ms"])
            if key in last_t and t < last_t[key]:
                problems.append(f"row {n}: t_ms goes backwards in {key}")
            last_t[key] = t
        except ValueError:
            pass
    if rows == 0:
        problems.append("no rows")
    return problems


def validate_dataset(path: str | Path) -> list[str]:
    return validate_dataset_text(Path(path).read_text(encoding="utf-8"))


def validate_model(obj: Any) -> list[str]:
    if not isinstance(obj, dict) or obj.get("model") != MODEL_KIND:
        return [f"model must be {MODEL_KIND!r}"]
    if obj.get("version") != 1:
        return ["version must be 1"]
    coeffs = obj.get("coefficients")
    if not isinstance(coeffs, dict) or not coeffs:
        return ["coefficients missing"]
    problems = []
    for k, v in coeffs.items():
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
            problems.append(f"coefficient {k}: finite number expected")
    return problems

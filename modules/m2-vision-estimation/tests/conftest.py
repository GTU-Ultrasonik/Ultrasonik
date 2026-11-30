"""Shared test setup: import path, settings, and the evidence the report is built from.

Each test records what it measured with `record(req, what, value, limit, op, unit)`;
the values go to reports/generated/metrics_<os>.json and the time series for the
plots to reports/generated/series/. tests/run_all.py turns them into the report.
"""
from __future__ import annotations

import json
import platform
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))
sys.path.insert(0, str(ROOT / "standins"))
sys.path.insert(0, str(ROOT / "tests"))

GEN = ROOT / "reports" / "generated"
OS = platform.system().lower()
_metrics: list[dict] = []


@pytest.fixture
def record(request):
    def _record(req: str, what: str, value, limit, op: str, unit: str = "", note: str = ""):
        v = float(value)
        ok = {"<": v < limit, "<=": v <= limit, ">": v > limit, ">=": v >= limit, "==": v == limit}[op]
        _metrics.append({"req": req, "test": request.node.name, "what": what, "value": round(v, 3),
                         "limit": limit, "op": op, "unit": unit, "pass": bool(ok), "note": note})
        return ok
    return _record


@pytest.fixture
def save_series():
    def _save(name: str, **arrays):
        d = GEN / "series"
        d.mkdir(parents=True, exist_ok=True)
        np.savez_compressed(d / f"{name}.npz", **{k: np.asarray(v) for k, v in arrays.items()})
    return _save


def pytest_sessionstart(session):
    (GEN / f"metrics_{OS}.json").unlink(missing_ok=True)   # never report a stale run


def pytest_sessionfinish(session, exitstatus):
    GEN.mkdir(parents=True, exist_ok=True)
    (GEN / f"metrics_{OS}.json").write_text(json.dumps(_metrics, indent=1), encoding="utf-8")

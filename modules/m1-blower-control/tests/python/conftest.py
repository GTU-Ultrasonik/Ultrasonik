"""Shared setup for the Python tests: import path and the evidence for the report."""
from __future__ import annotations

import json
import platform
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
GEN = ROOT / "reports" / "generated"
OS = platform.system().lower()
_metrics: list[dict] = []


@pytest.fixture
def record(request):
    def _record(req, what, value, limit, op, unit=""):
        v = float(value)
        ok = {"<": v < limit, "<=": v <= limit, ">=": v >= limit, "==": v == limit}[op]
        _metrics.append({"req": req, "what": what, "value": round(v, 3), "limit": limit, "op": op, "unit": unit})
        return ok
    return _record


def pytest_sessionfinish(session, exitstatus):
    GEN.mkdir(parents=True, exist_ok=True)
    (GEN / f"metrics_python_{OS}.jsonl").write_text("".join(json.dumps(m) + "\n" for m in _metrics), encoding="utf-8")

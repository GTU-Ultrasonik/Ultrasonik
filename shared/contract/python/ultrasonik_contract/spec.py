"""Loads the machine-readable contract (schemas/contract.json).

The file is the single source of truth for message fields, enums, ports,
timeouts and the live-parameter table. It is found next to this package
(shared/contract/schemas) or through the ULTRASONIK_CONTRACT environment
variable when the package is installed elsewhere.
"""
from __future__ import annotations

import json
import os
from functools import lru_cache
from pathlib import Path
from typing import Any


class ContractError(ValueError):
    """A message or file does not follow the contract."""


def contract_path() -> Path:
    env = os.environ.get("ULTRASONIK_CONTRACT")
    if env:
        return Path(env)
    return Path(__file__).resolve().parents[2] / "schemas" / "contract.json"


@lru_cache(maxsize=1)
def load() -> dict[str, Any]:
    with contract_path().open(encoding="utf-8") as fh:
        return json.load(fh)


def version() -> str:
    return load()["version"]


def ports() -> dict[str, int]:
    return dict(load()["ports"])


def timeouts_ms() -> dict[str, int]:
    return dict(load()["timeouts_ms"])


def enum(name: str) -> list[str]:
    return list(load()["enums"][name])


def parameters() -> list[dict[str, Any]]:
    return [dict(p) for p in load()["parameters"]]


def parameter(name: str) -> dict[str, Any] | None:
    for p in load()["parameters"]:
        if p["name"] == name:
            return dict(p)
    return None


def read_only_limits() -> list[dict[str, Any]]:
    return [dict(p) for p in load()["read_only_limits"]]


def commands() -> dict[str, Any]:
    return dict(load()["commands"])


def check_parameter(name: str, value: Any) -> str:
    """Returns "ok" or the refusal reason used in acks (same names as M3)."""
    for lim in load()["read_only_limits"]:
        if lim["name"] == name:
            return "read_only"
    p = parameter(name)
    if p is None:
        return "unknown_param"
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return "not_a_number"
    if value != value or value in (float("inf"), float("-inf")):
        return "not_a_number"
    if value < p["min"] or value > p["max"]:
        return "out_of_range"
    return "ok"

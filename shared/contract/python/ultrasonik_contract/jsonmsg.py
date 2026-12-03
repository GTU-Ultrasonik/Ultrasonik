"""JSON network messages: one message per UDP datagram, each with type, src,
session and t. The browser receives the same JSON over WebSocket.

validate() checks a decoded message against schemas/contract.json and returns a
list of problems (empty = valid). Unknown extra fields are allowed so that a
module may add diagnostics without breaking receivers.
"""
from __future__ import annotations

import json
import math
from typing import Any

from .spec import ContractError, load

MAX_DATAGRAM = 1400


def make(msg_type: str, src: str, session: int, t: int, **fields: Any) -> dict[str, Any]:
    msg: dict[str, Any] = {"type": msg_type, "src": src, "session": int(session), "t": int(t)}
    msg.update(fields)
    return msg


def encode(msg: dict[str, Any]) -> bytes:
    data = json.dumps(msg, separators=(",", ":"), ensure_ascii=True, allow_nan=False).encode("ascii")
    if len(data) > MAX_DATAGRAM:
        raise ContractError(f"message too long ({len(data)} > {MAX_DATAGRAM})")
    return data


def _reject_constant(name: str) -> float:
    raise ValueError(f"non-finite number {name}")


def decode(data: bytes) -> dict[str, Any]:
    """Parses one datagram; raises ContractError for anything malformed."""
    if not data or len(data) > MAX_DATAGRAM:
        raise ContractError("size")
    try:
        msg = json.loads(data.decode("utf-8"), parse_constant=_reject_constant)
    except (UnicodeDecodeError, ValueError, RecursionError) as exc:
        raise ContractError(f"not json: {exc.__class__.__name__}") from None
    if not isinstance(msg, dict):
        raise ContractError("not_an_object")
    problems = validate_common(msg)
    if problems:
        raise ContractError(problems[0])
    return msg


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _is_number(v: Any) -> bool:
    return (isinstance(v, (int, float)) and not isinstance(v, bool)) and math.isfinite(v)


def _check(name: str, spec: dict[str, Any], v: Any, enums: dict[str, list[str]]) -> str | None:
    if v is None:
        return None if spec.get("nullable") else f"{name}: null not allowed"
    t = spec["type"]
    if t == "string":
        if not isinstance(v, str):
            return f"{name}: string expected"
        allowed = spec.get("enum")
        if isinstance(allowed, str):
            allowed = enums[allowed]
        if allowed is not None and v not in allowed:
            return f"{name}: {v!r} not in {allowed}"
    elif t == "bool":
        if not isinstance(v, bool):
            return f"{name}: bool expected"
    elif t == "int":
        if not _is_int(v):
            return f"{name}: integer expected"
    elif t == "u32":
        if not _is_int(v) or not 0 <= v <= 0xFFFFFFFF:
            return f"{name}: u32 expected"
    elif t == "number":
        if not _is_number(v):
            return f"{name}: number expected"
    elif t == "object":
        if not isinstance(v, dict):
            return f"{name}: object expected"
    elif t == "array":
        if not isinstance(v, list):
            return f"{name}: array expected"
        if len(v) < spec.get("min_items", 0) or len(v) > spec.get("max_items", 1 << 30):
            return f"{name}: {len(v)} items outside [{spec.get('min_items', 0)}, {spec.get('max_items')}]"
        for i, item in enumerate(v):
            if not isinstance(item, dict):
                return f"{name}[{i}]: object expected"
            for key, sub in spec["items"].items():
                if key not in item:
                    if sub.get("required"):
                        return f"{name}[{i}].{key}: missing"
                    continue
                err = _check(f"{name}[{i}].{key}", sub, item[key], enums)
                if err:
                    return err
    if _is_number(v) and not isinstance(v, bool):
        if "min" in spec and v < spec["min"]:
            return f"{name}: {v} below {spec['min']}"
        if "max" in spec and v > spec["max"]:
            return f"{name}: {v} above {spec['max']}"
    return None


def validate_common(msg: dict[str, Any]) -> list[str]:
    spec = load()["json"]
    enums = load()["enums"]
    problems = []
    for key, s in spec["common"].items():
        if key not in msg:
            problems.append(f"{key}: missing")
            continue
        err = _check(key, s, msg[key], enums)
        if err:
            problems.append(err)
    return problems


def validate(msg: Any) -> list[str]:
    """Full check of one message (common fields + the fields of its type)."""
    if not isinstance(msg, dict):
        return ["not_an_object"]
    problems = validate_common(msg)
    if problems:
        return problems
    spec = load()["json"]["messages"].get(msg["type"])
    if spec is None:
        return [f"type: unknown message type {msg['type']!r}"]
    enums = load()["enums"]
    for key, s in spec["fields"].items():
        if key not in msg:
            if s.get("required"):
                problems.append(f"{key}: missing")
            continue
        err = _check(key, s, msg[key], enums)
        if err:
            problems.append(err)
    if msg["type"] == "command":
        cmd = msg.get("cmd")
        if cmd == "set" and (not isinstance(msg.get("param"), str) or "value" not in msg):
            problems.append("set: param and value required")
        if cmd == "mode" and not isinstance(msg.get("mode"), str):
            problems.append("mode: mode required")
    return problems

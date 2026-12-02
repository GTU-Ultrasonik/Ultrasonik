"""Session files: recorded messages, one JSON object per line.

A session file is what the gateway logs: every message with the time the gateway received
it. M4 reads session files to test the ghost ball and to show a recording in the twin, and
writes synthetic ones for its stand-alone tests.

The name of the receive-time field is provisional until the contract freeze; it is defined
once here (and once in the twin's ``wire.ts``).
"""

from __future__ import annotations

import json
from collections.abc import Iterable, Iterator
from pathlib import Path
from typing import Any

from . import wire

# Gateway receive time in ms, added to every logged or forwarded message.
KEY_RECEIVED = "rx"


class SessionError(ValueError):
    """A session file cannot be read."""


def write_session(path: Path | str, lines: Iterable[tuple[int, dict[str, Any]]]) -> Path:
    """Writes (receive time in ms, message) pairs as a session file and returns its path."""
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("w", encoding="utf-8", newline="\n") as handle:
        for received_ms, message in lines:
            record = dict(message)
            record[KEY_RECEIVED] = int(received_ms)
            handle.write(json.dumps(record, separators=(",", ":"), allow_nan=False))
            handle.write("\n")
    return target


def read_session(path: Path | str) -> Iterator[tuple[int, dict[str, Any]]]:
    """Yields (receive time in ms, message) for every line of a session file."""
    source = Path(path)
    with source.open("r", encoding="utf-8") as handle:
        for number, line in enumerate(handle, start=1):
            text = line.strip()
            if not text:
                continue
            try:
                record = json.loads(text)
            except json.JSONDecodeError as error:
                raise SessionError(f"{source}, line {number}: not valid JSON") from error
            if not isinstance(record, dict) or not isinstance(record.get(KEY_RECEIVED), int):
                raise SessionError(f"{source}, line {number}: no receive time '{KEY_RECEIVED}'")
            received_ms = record.pop(KEY_RECEIVED)
            yield received_ms, record


def statuses(path: Path | str) -> list[tuple[int, wire.Status]]:
    """All ``status`` messages of a session file with their receive times."""
    result = []
    for received_ms, message in read_session(path):
        if message.get(wire.KEY_TYPE) == wire.TYPE_STATUS:
            result.append((received_ms, wire.status_from(message)))
    return result

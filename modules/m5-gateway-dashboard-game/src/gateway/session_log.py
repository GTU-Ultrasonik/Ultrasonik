"""Session log: JSON lines, every message at full rate with the gateway receive time."""
from __future__ import annotations

import json
import time
from pathlib import Path
from typing import IO, Any, Iterator

from . import contract_path  # noqa: F401
from ultrasonik_contract import files, spec


def now_name() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S")


class SessionLog:
    """Writes the log; lines are buffered and flushed at least every 0.5 s."""

    def __init__(self, log_dir: Path, started: str | None = None, extra: dict[str, Any] | None = None):
        log_dir.mkdir(parents=True, exist_ok=True)
        started = started or now_name()
        name = files.log_file_name(started)
        path = log_dir / name
        n = 1
        while path.exists():  # two gateways started in the same second
            path = log_dir / name.replace(".jsonl", f"_{n}.jsonl")
            n += 1
        self.path = path
        self._fh: IO[str] | None = path.open("w", encoding="utf-8", newline="\n")
        header = {"log": files.LOG_KIND, "contract": spec.version(), "started": started.replace(":", "-")}
        header.update(extra or {})
        self._fh.write(json.dumps(header) + "\n")
        self._last_flush = time.monotonic()
        self.lines = 0

    def write(self, rx_ms: float, direction: str, peer: str, msg: dict[str, Any]) -> None:
        if self._fh is None:
            return
        self._fh.write(json.dumps({"rx": round(rx_ms, 3), "dir": direction, "peer": peer, "msg": msg},
                                  separators=(",", ":")) + "\n")
        self.lines += 1
        if time.monotonic() - self._last_flush > 0.5:
            self._fh.flush()
            self._last_flush = time.monotonic()

    def close(self) -> None:
        if self._fh is not None:
            self._fh.flush()
            self._fh.close()
            self._fh = None


def read_log(path: Path) -> tuple[dict[str, Any], Iterator[dict[str, Any]]]:
    """Returns (header, records). Lines that cannot be read are skipped."""
    fh = Path(path).open(encoding="utf-8")
    header = json.loads(fh.readline())
    if header.get("log") != files.LOG_KIND:
        fh.close()
        raise ValueError(f"{path} is not a session log")

    def records() -> Iterator[dict[str, Any]]:
        with fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    rec = json.loads(line)
                except ValueError:
                    continue
                if isinstance(rec, dict) and isinstance(rec.get("msg"), dict):
                    yield rec

    return header, records()

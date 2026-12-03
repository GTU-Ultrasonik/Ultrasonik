"""Validator for every module's tests:  python -m ultrasonik_contract FILE [FILE ...]

.jsonl -> session log (or one JSON message per line if there is no session header)
.csv   -> characterization dataset
.json  -> model parameter file, or a single JSON message
.bin   -> raw serial bytes (every frame must have a correct CRC and a known type)
Exit code 0 when every file is valid.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

from . import binary, files, jsonmsg


def check(path: Path) -> list[str]:
    suffix = path.suffix.lower()
    if suffix == ".csv":
        return files.validate_dataset(path)
    if suffix == ".bin":
        dec = binary.Decoder()
        frames = dec.feed(path.read_bytes())
        problems = [f"{dec.crc_errors} frame(s) with a wrong CRC"] if dec.crc_errors else []
        for f in frames:
            if f.name is None:
                problems.append(f"unknown type 0x{f.type:02x}")
            else:
                try:
                    f.fields()
                except ValueError as exc:
                    problems.append(str(exc))
        return problems
    text = path.read_text(encoding="utf-8")
    if suffix == ".jsonl":
        lines = text.splitlines()
        first = json.loads(lines[0]) if lines and lines[0].strip() else {}
        if isinstance(first, dict) and first.get("log") == files.LOG_KIND:
            return files.validate_log_lines(lines)
        out = []
        for n, line in enumerate(lines, 1):
            if line.strip():
                out += [f"line {n}: {p}" for p in jsonmsg.validate(json.loads(line))]
        return out
    obj = json.loads(text)
    if isinstance(obj, dict) and "model" in obj:
        return files.validate_model(obj)
    return jsonmsg.validate(obj)


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    bad = 0
    for name in argv:
        try:
            problems = check(Path(name))
        except (OSError, ValueError) as exc:
            problems = [str(exc)]
        if problems:
            bad += 1
            print(f"FAIL {name}")
            for p in problems[:50]:
                print(f"  - {p}")
        else:
            print(f"OK   {name}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

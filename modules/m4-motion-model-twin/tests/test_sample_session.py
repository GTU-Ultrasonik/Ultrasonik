"""The sample session shipped with the twin page is what the Python programs write.

The twin page offers ``twin/public/sample_session.jsonl`` as its sample. The file is made
by ``scripts/make_synthetic_session.py --sample``. This test makes the session again and
compares it with the shipped file, so the twin is never tested against an outdated sample
(for example after a change of the wire layer). Numbers may differ by one unit, because
the last digit of a rounded value can depend on the system's maths library.
"""

from __future__ import annotations

from pathlib import Path

from ultrasonik_m4 import wire
from ultrasonik_m4.session import read_session
from ultrasonik_m4.synthetic import SAMPLE_GHOST_MODEL, make_session

SAMPLE = Path(__file__).resolve().parents[1] / "twin" / "public" / "sample_session.jsonl"
NUMBER_TOLERANCE = 1.0


def differences(made: object, shipped: object, where: str) -> list[str]:
    """Places where two decoded JSON values differ by more than the tolerance."""
    if isinstance(made, bool) or isinstance(shipped, bool):
        return [] if made == shipped else [where]
    if isinstance(made, int | float) and isinstance(shipped, int | float):
        return [] if abs(made - shipped) <= NUMBER_TOLERANCE else [where]
    if isinstance(made, dict) and isinstance(shipped, dict):
        if set(made) != set(shipped):
            return [f"{where}: keys {sorted(made)} != {sorted(shipped)}"]
        found: list[str] = []
        for key in made:
            found += differences(made[key], shipped[key], f"{where}.{key}")
        return found
    if isinstance(made, list) and isinstance(shipped, list):
        if len(made) != len(shipped):
            return [f"{where}: length {len(made)} != {len(shipped)}"]
        found = []
        for index, (left, right) in enumerate(zip(made, shipped, strict=True)):
            found += differences(left, right, f"{where}[{index}]")
        return found
    return [] if made == shipped else [where]


def test_shipped_sample_matches_a_fresh_one(config):
    made = make_session(config, SAMPLE_GHOST_MODEL, sample=True)
    shipped = list(read_session(SAMPLE))
    assert len(made) == len(shipped), (
        "the sample session is outdated: run  python scripts/make_synthetic_session.py --sample"
    )
    found: list[str] = []
    for index, ((made_rx, made_message), (shipped_rx, shipped_message)) in enumerate(
        zip(made, shipped, strict=True)
    ):
        if abs(made_rx - shipped_rx) > NUMBER_TOLERANCE:
            found.append(f"line {index + 1}: receive time")
        found += differences(made_message, shipped_message, f"line {index + 1}")
    assert found == [], (
        f"{len(found)} differences, first: {found[:5]}; "
        "run  python scripts/make_synthetic_session.py --sample"
    )


def test_sample_has_every_state_and_message_the_twin_shows():
    types = set()
    states = set()
    for _, message in read_session(SAMPLE):
        types.add(message[wire.KEY_TYPE])
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS:
            states.add(message[wire.KEY_STATE])
    assert types == {wire.TYPE_HEIGHT, wire.TYPE_STATUS, wire.TYPE_MODEL_HEIGHT}
    assert states == {wire.STATE_IDLE, wire.STATE_LAUNCH, wire.STATE_RUN, wire.STATE_FAULT}


def test_sample_uses_unix_line_endings():
    assert b"\r" not in SAMPLE.read_bytes()

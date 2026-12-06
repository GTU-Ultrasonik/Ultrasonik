"""Generates test_vectors/vectors.json and test_vectors/json_vectors.json.

Run only when the contract changes:  python shared/contract/tests/make_vectors.py
The output is committed; both the Python and the C++ tests read it. The three
frames M3 has used since its first tests are included with M3's own session,
sequence and field values, and their bytes are checked against M3's fixture.
"""
from __future__ import annotations

import json
import random
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "python"))

from ultrasonik_contract import binary, jsonmsg, spec  # noqa: E402

OUT = ROOT / "test_vectors"


def frame_vec(name: str, session: int, seq: int, fields: dict[str, int]) -> dict:
    raw = binary.encode(name, session, seq, fields)
    return {"name": name, "type": binary.MESSAGES[name].type, "session": session, "seq": seq,
            "fields": fields, "hex": raw.hex()}


def frames() -> list[dict]:
    v = [
        # identical to modules/m3-control-firmware/fixtures/contract_test_vectors.json
        frame_vec("height", 287454020, 7, dict(raw_mm=512, filt_mm=505, vel_mm_s=-120, flags=3, frame_no=1234,
                                               capture_us=9876543210, fps_x10=601)),
        frame_vec("fan_cmd", 3735928559, 42, dict(bottom_rpm=3150, top_level=2, flags=1)),
        frame_vec("fan_state", 16909060, 99, dict(bottom_rpm=3001, bottom_power_pm=512, top_power_pm=0, state=1,
                                                  fault_code=0, echo_seq=41)),
        # every other message and the edges of each field
        frame_vec("height", 1, 0, dict(raw_mm=-32768, filt_mm=32767, vel_mm_s=0, flags=4, frame_no=4294967295,
                                       capture_us=18446744073709551615, fps_x10=0)),
        frame_vec("height", 0xFFFFFFFF, 0xFFFFFFFF, dict(raw_mm=0, filt_mm=0, vel_mm_s=-1, flags=0, frame_no=0,
                                                         capture_us=0, fps_x10=1200)),
        frame_vec("fan_cmd", 5, 1, dict(bottom_rpm=0, top_level=0, flags=2)),
        frame_vec("fan_cmd", 5, 2, dict(bottom_rpm=6000, top_level=3, flags=3)),
        frame_vec("fan_config", 77, 3, dict(kp_x1000=1500, ki_x1000=250, rate_rpm_s=8000, power_limit_pm=900)),
        frame_vec("fan_config", 77, 4, dict(kp_x1000=65535, ki_x1000=0, rate_rpm_s=65535, power_limit_pm=0)),
        frame_vec("fan_state", 9, 1000, dict(bottom_rpm=65535, bottom_power_pm=1000, top_power_pm=700, state=4,
                                             fault_code=4, echo_seq=4294967295)),
        # 1.2.0: M1-local items and the new fault code
        frame_vec("fan_cmd", 6, 1, dict(bottom_rpm=450, top_level=0, flags=0x05)),  # enable + BENCH: 45.0 % power
        frame_vec("fan_state", 9, 1001, dict(bottom_rpm=0, bottom_power_pm=0, top_power_pm=0, state=3,
                                             fault_code=7, echo_seq=12)),  # fault, new_session
        frame_vec("sim_ctrl", 0x51A, 0, dict(flags=0x01)),
        frame_vec("sim_ctrl", 0x51A, 1, dict(flags=0x0F)),
        frame_vec("game_in", 0x12345678, 10, dict(ball_mm=450, range_lo_mm=100, range_hi_mm=850, game_enabled=1,
                                                  obstacle_speed=3)),
        frame_vec("game_in", 0x12345678, 11, dict(ball_mm=-32768, range_lo_mm=-5, range_hi_mm=32767, game_enabled=0,
                                                  obstacle_speed=10)),
        frame_vec("game_out", 0xCAFEBABE, 20, dict(zone=5, in_zone=1, phase=2, score=65535, knob_pm=1000)),
        frame_vec("game_out", 0xCAFEBABE, 21, dict(zone=0, in_zone=0, phase=0, score=0, knob_pm=0)),
        frame_vec("game_out", 0xCAFEBABE, 22, dict(zone=3, in_zone=0, phase=3, score=12, knob_pm=487)),
    ]
    return v


def h(name, session, seq, **f):
    return binary.encode(name, session, seq, f)


FC = dict(bottom_rpm=3000, top_level=0, flags=1)


def streams() -> list[dict]:
    good1 = h("fan_cmd", 100, 1, **FC)
    good2 = h("fan_cmd", 100, 2, **FC)
    good3 = h("fan_cmd", 100, 3, **FC)
    bad_crc = bytearray(good2)
    bad_crc[-1] ^= 0xFF
    bad_len = bytearray(good2)
    bad_len[3] = 200  # length byte corrupted: must not swallow the next good frame
    restart = h("fan_cmd", 555, 0, **FC)
    s = []

    def case(name, data, expect, crc_errors):
        s.append({"name": name, "hex": bytes(data).hex(),
                  "expect": [{"type": t, "session": se, "seq": q, "seq_result": r} for t, se, q, r in expect],
                  "crc_errors": crc_errors})

    F = binary.FAN_CMD
    case("three_good", good1 + good2 + good3,
         [(F, 100, 1, "new_session"), (F, 100, 2, "new"), (F, 100, 3, "new")], 0)
    # a false start (A5 5A 01 A5 ...) claims 165 payload bytes; once they have arrived its
    # CRC fails and the search resumes inside it, so good2 is still found
    case("garbage_between", b"\x00\xA5\x13" + good1 + b"\xA5\xA5\x5A\x01" + good2 + bytes(200),
         [(F, 100, 1, "new_session"), (F, 100, 2, "new")], 1)
    case("bad_crc_dropped", good1 + bytes(bad_crc) + good3,
         [(F, 100, 1, "new_session"), (F, 100, 3, "new")], 1)
    case("bad_length_resync", good1 + bytes(bad_len) + good3 + bytes(255),
         [(F, 100, 1, "new_session"), (F, 100, 3, "new")], 1)
    case("duplicate_ignored", good1 + good2 + good2 + good1 + good3,
         [(F, 100, 1, "new_session"), (F, 100, 2, "new"), (F, 100, 2, "old"), (F, 100, 1, "old"),
          (F, 100, 3, "new")], 0)
    case("session_restart_from_zero", good1 + good2 + restart + h("fan_cmd", 555, 1, **FC),
         [(F, 100, 1, "new_session"), (F, 100, 2, "new"), (F, 555, 0, "new_session"), (F, 555, 1, "new")], 0)
    case("old_session_after_restart_is_new_session", good2 + restart + good3,
         [(F, 100, 2, "new_session"), (F, 555, 0, "new_session"), (F, 100, 3, "new_session")], 0)
    case("trailing_start_byte", good1 + b"\xA5",
         [(F, 100, 1, "new_session")], 0)
    return s


def corrupted(n: int = 1000) -> list[str]:
    """Valid frames with 1 to 3 flipped bits after the start bytes. CRC-16/CCITT has
    Hamming distance 4 at these lengths, so every one of them must be rejected."""
    rng = random.Random(396)
    pool = [bytes.fromhex(f["hex"]) for f in frames()]
    out = []
    while len(out) < n:
        f = bytearray(rng.choice(pool))
        bits = rng.sample(range(16, len(f) * 8), rng.randint(1, 3))
        for b in bits:
            f[b // 8] ^= 1 << (b % 8)
        dec = binary.Decoder()
        if dec.feed(bytes(f)):
            raise AssertionError("a corrupted frame passed the CRC")
        out.append(bytes(f).hex())
    return out


def json_vectors() -> dict:
    T = 123456
    good = [
        jsonmsg.make("height", "m2", 11, T, raw_mm=512.3, raw_valid=True, filt_mm=510.9, vel_mm_s=-12.5,
                     filt_valid=True, bridged=False, frame=1234, capture_us=9876543210, fps=60.2),
        jsonmsg.make("height", "m2", 11, T, raw_mm=None, raw_valid=False, filt_mm=None, vel_mm_s=None,
                     filt_valid=False, bridged=False, frame=1235, capture_us=9876559877, fps=54.0),
        jsonmsg.make("status", "m3", 22, T, state="run", fault="none", mode="hold", target_valid=True,
                     target_mm=500.0, h_used_mm=498.2, n_wanted_rpm=3120, rpm=3105, bottom_power_pm=520,
                     top_power_pm=0, top_level=0, m1_state=2, game_phase=0, game_score=0, ball_stuck=False,
                     diag={"commands": 3}),
        jsonmsg.make("target_points", "m4", 33, T, points=[{"t": 1400, "h": 500, "ff": 0, "top": 0},
                                                          {"t": 1433, "h": 502.5, "ff": 12.0, "top": 1}]),
        jsonmsg.make("model_height", "m4", 33, T, h_mm=487.0, valid=True, reset=False),
        jsonmsg.make("command", "m5", 44, T, request_id=7, cmd="set", param="kp", value=1.4),
        jsonmsg.make("command", "m5", 44, T, request_id=8, cmd="mode", mode="wave"),
        jsonmsg.make("command", "m5", 44, T, request_id=9, cmd="start"),
        jsonmsg.make("ack", "m3", 22, T, request_id=7, cmd="set", ok=True, pending=False, param="kp", applied=1.4,
                     reason="ok"),
        jsonmsg.make("ack", "m3", 22, T, request_id=10, cmd="set", ok=False, pending=False, param="kp",
                     applied=1.2, reason="out_of_range"),
        jsonmsg.make("marker", "m5", 44, T, request_id=7, label="kp 1.2 -> 1.4", param="kp", value=1.4,
                     module="m3"),
        jsonmsg.make("health", "m5", 44, T, modules={"m2": {"online": True, "age_ms": 16}}),
    ]
    bad = [
        ({"src": "m2", "session": 1, "t": 1}, "type: missing"),
        ({"type": "height", "src": "m9", "session": 1, "t": 1}, "src:"),
        ({"type": "height", "src": "m2", "session": -1, "t": 1}, "session: u32 expected"),
        ({"type": "height", "src": "m2", "session": 1, "t": 1.5}, "t: integer expected"),
        ({"type": "status", "src": "m3", "session": 1, "t": 1, "state": "flying", "fault": "none", "mode": "hold",
          "rpm": 0, "bottom_power_pm": 0, "top_power_pm": 0}, "state:"),
        ({"type": "target_points", "src": "m4", "session": 1, "t": 1, "points": []}, "points:"),
        ({"type": "target_points", "src": "m4", "session": 1, "t": 1, "points": [{"t": 1}]}, "points[0].h: missing"),
        ({"type": "command", "src": "m5", "session": 1, "t": 1, "request_id": 1, "cmd": "launch"}, "cmd:"),
        ({"type": "command", "src": "m5", "session": 1, "t": 1, "request_id": 1, "cmd": "set"}, "set:"),
        ({"type": "ack", "src": "m3", "session": 1, "t": 1, "request_id": 1, "cmd": "set", "ok": "yes",
          "reason": "ok"}, "ok: bool expected"),
        ({"type": "unknown_kind", "src": "m3", "session": 1, "t": 1}, "type: unknown"),
    ]
    return {
        "good": [{"msg": m, "json": jsonmsg.encode(m).decode()} for m in good],
        "bad": [{"msg": m, "problem_starts_with": p} for m, p in bad],
        "malformed_datagrams_hex": [b.hex() for b in (b"", b"{", b"[]", b"null", b"\xff\xfe", b'{"type":1}',
                                                      b'{"type":"height","src":"m2","session":1,"t":NaN}',
                                                      b"x" * 1500)],
    }


def main() -> None:
    OUT.mkdir(exist_ok=True)
    m3 = ROOT.parents[1] / "modules/m3-control-firmware/fixtures/contract_test_vectors.json"
    fr = frames()
    if m3.exists():
        m3v = json.loads(m3.read_text(encoding="utf-8"))
        for i, mv in enumerate(m3v["frames"]):
            assert fr[i]["hex"] == mv["hex"], f"layout differs from M3 for {mv['name']}"
    vec = {
        "_note": "Generated by tests/make_vectors.py; do not edit by hand.",
        "contract": spec.version(),
        "crc_check": {"ascii": "123456789", "crc": 0x29B1},
        "frames": fr,
        "streams": streams(),
        "corrupted": corrupted(),
    }
    (OUT / "vectors.json").write_text(json.dumps(vec, indent=1) + "\n", encoding="utf-8")
    jv = json_vectors()
    jv = {"_note": "Generated by tests/make_vectors.py; do not edit by hand.", "contract": spec.version(), **jv}
    (OUT / "json_vectors.json").write_text(json.dumps(jv, indent=1) + "\n", encoding="utf-8")
    print(f"wrote {len(fr)} frames, {len(vec['streams'])} streams, {len(vec['corrupted'])} corrupted, "
          f"{len(jv['good'])}+{len(jv['bad'])} JSON vectors")


if __name__ == "__main__":
    main()

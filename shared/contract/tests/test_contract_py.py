"""T5.1 (Python side) and validator tests for the shared contract."""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))

from ultrasonik_contract import ContractError, binary, files, jsonmsg, spec  # noqa: E402

VEC = json.loads((ROOT / "test_vectors" / "vectors.json").read_text(encoding="utf-8"))
JV = json.loads((ROOT / "test_vectors" / "json_vectors.json").read_text(encoding="utf-8"))


def test_R5_1_crc_check_value():
    assert binary.crc16(b"123456789") == 0x29B1 == VEC["crc_check"]["crc"]


@pytest.mark.parametrize("v", VEC["frames"], ids=lambda v: f"{v['name']}-{v['seq']}")
def test_R5_1_frame_encode_bytes_equal(v):
    assert binary.encode(v["name"], v["session"], v["seq"], v["fields"]).hex() == v["hex"]


@pytest.mark.parametrize("v", VEC["frames"], ids=lambda v: f"{v['name']}-{v['seq']}")
def test_R5_1_frame_decode_values_equal(v):
    dec = binary.Decoder()
    (f,) = dec.feed(bytes.fromhex(v["hex"]))
    assert (f.type, f.session, f.seq, f.name) == (v["type"], v["session"], v["seq"], v["name"])
    assert f.fields() == v["fields"]


def test_R5_1_frames_split_into_single_bytes():
    data = b"".join(bytes.fromhex(v["hex"]) for v in VEC["frames"])
    dec = binary.Decoder()
    got = []
    for b in data:
        got += dec.feed(bytes([b]))
    assert [f.seq for f in got] == [v["seq"] for v in VEC["frames"]]


@pytest.mark.parametrize("s", VEC["streams"], ids=lambda s: s["name"])
def test_R5_1_streams_and_sequence_rules(s):
    dec = binary.Decoder()
    tracker = binary.SeqTracker()
    got = []
    for f in dec.feed(bytes.fromhex(s["hex"])):
        got.append({"type": f.type, "session": f.session, "seq": f.seq,
                    "seq_result": tracker.accept(f.session, f.seq)})
    assert got == s["expect"]
    assert dec.crc_errors == s["crc_errors"]


def test_R5_1_thousand_corrupted_frames_all_rejected():
    dec = binary.Decoder()
    accepted = 0
    for hx in VEC["corrupted"]:
        accepted += len(dec.feed(bytes.fromhex(hx)))
        dec = binary.Decoder()  # each corrupted frame on its own
    assert len(VEC["corrupted"]) == 1000
    assert accepted == 0


def test_R5_1_corrupted_frames_in_one_stream_do_not_hide_good_ones():
    good = bytes.fromhex(VEC["frames"][1]["hex"])
    data = b"".join(bytes.fromhex(hx) + good for hx in VEC["corrupted"])
    dec = binary.Decoder()
    frames = dec.feed(data)
    assert len(frames) == 1000 and all(f.payload == frames[0].payload for f in frames)


def test_pack_rejects_bad_fields():
    with pytest.raises(ContractError):
        binary.pack_payload("fan_cmd", {"bottom_rpm": 70000, "top_level": 0, "flags": 0})
    with pytest.raises(ContractError):
        binary.pack_payload("fan_cmd", {"bottom_rpm": 1, "top_level": 0})
    with pytest.raises(ContractError):
        binary.pack_payload("fan_cmd", {"bottom_rpm": 1, "top_level": 0, "flags": 0, "x": 1})
    with pytest.raises(ContractError):
        binary.unpack_payload("fan_cmd", b"\x00")


def test_contract_lengths_match_header():
    header = (ROOT / "cpp" / "ultrasonik_contract.h").read_text(encoding="utf-8")
    for name, d in binary.MESSAGES.items():
        assert f"#define UC_{name.upper()}_LEN {d.length}u" in header
        assert f"UC_{name.upper()} = 0x{d.type:02X}" in header


@pytest.mark.parametrize("v", JV["good"], ids=lambda v: v["msg"]["type"])
def test_json_good_messages_valid_and_canonical(v):
    assert jsonmsg.validate(v["msg"]) == []
    assert jsonmsg.encode(v["msg"]).decode() == v["json"]
    assert jsonmsg.decode(v["json"].encode()) == v["msg"]


@pytest.mark.parametrize("v", JV["bad"], ids=lambda v: v["problem_starts_with"])
def test_json_bad_messages_rejected_with_reason(v):
    problems = jsonmsg.validate(v["msg"])
    assert problems and problems[0].startswith(v["problem_starts_with"]), problems


@pytest.mark.parametrize("hx", JV["malformed_datagrams_hex"])
def test_json_malformed_datagrams_raise(hx):
    with pytest.raises(ContractError):
        jsonmsg.decode(bytes.fromhex(hx))


def test_parameter_table_and_checks():
    names = [p["name"] for p in spec.parameters()]
    assert len(names) == len(set(names))
    for p in spec.parameters():
        assert p["owner"] in ("m2", "m3", "m4")
        assert p["min"] <= p["default"] <= p["max"]
        assert spec.check_parameter(p["name"], p["default"]) == "ok"
        assert spec.check_parameter(p["name"], p["max"] + 1) == "out_of_range"
        # the dashboard's info box: what it is, what raising and lowering it does
        assert all(isinstance(p["help"].get(k), str) and p["help"][k] for k in ("what", "up", "down")), p["name"]
    assert spec.check_parameter("abs_max_rpm", 1) == "read_only"
    assert spec.check_parameter("nope", 1) == "unknown_param"
    assert spec.check_parameter("kp", "1") == "not_a_number"
    assert spec.check_parameter("kp", float("nan")) == "not_a_number"


def test_m3_parameter_ranges_match_m3_table():
    """The M3 entries in the contract equal M3's own range table (m3_cmd_check.c)."""
    src = ROOT.parents[1] / "modules/m3-control-firmware/src/core/m3_core/m3_cmd_check.c"
    if not src.exists():
        pytest.skip("M3 source not present")
    import re
    table = {m[0]: (float(m[1]), float(m[2])) for m in
             re.findall(r'\{"(\w+)",\s*([-\d.]+)f,\s*([-\d.]+)f,\s*true\}', src.read_text(encoding="utf-8"))}
    ours = {p["name"]: (p["min"], p["max"]) for p in spec.parameters() if p["owner"] == "m3"}
    assert ours == table


def test_log_name_is_windows_safe():
    assert files.log_file_name("2026-12-04T14:30:05") == "session_2026-12-04_14-30-05.jsonl"


def test_log_validator():
    header = json.dumps({"log": files.LOG_KIND, "contract": spec.version(), "started": "2026-12-04T14-30-05"})
    good = json.dumps({"rx": 1.5, "dir": "in", "peer": "m4", "msg": JV["good"][4]["msg"]})
    assert files.validate_log_lines([header, good]) == []
    back = json.dumps({"rx": 1.0, "dir": "in", "peer": "m4", "msg": JV["good"][4]["msg"]})
    assert any("backwards" in p for p in files.validate_log_lines([header, good, back]))
    assert files.validate_log_lines(['{"x":1}'])


def test_dataset_validator():
    head = ",".join(files.DATASET_COLUMNS)
    ok = head + "\n0,speed_curve,1,1000,0,,980,300,0,2,,0\n10,speed_curve,1,1000,0,,990,300,0,2,512.5,1\n"
    assert files.validate_dataset_text(ok) == []
    assert files.validate_dataset_text("a,b\n1,2\n")
    bad = head + "\n10,s,1,1000,5,,980,300,0,2,,0\n0,s,1,1000,0,,980,300,0,2,,0\n"
    probs = files.validate_dataset_text(bad)
    assert any("top_level" in p for p in probs) and any("backwards" in p for p in probs)


def test_model_validator():
    assert files.validate_model({"model": "ultrasonik-plant", "version": 1, "coefficients": {"tau_s": 0.12}}) == []
    assert files.validate_model({"model": "x"})
    assert files.validate_model({"model": "ultrasonik-plant", "version": 1, "coefficients": {"a": "1"}})

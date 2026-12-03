"""Height frame and JSON messages (PROVISIONAL layout, same as M3's decoder)."""
import json

import pytest

from m2vision import contract
from serial_receiver import HeightReceiver

from conftest import ROOT

VECTORS = json.loads((ROOT / "fixtures" / "height_vectors.json").read_text(encoding="utf-8"))
NAN = float("nan")
MSGS = {
    "valid, filtered": contract.HeightMsg(1234, 20_583_333, 512.4, True, 510.6, -87.2, True, False, 60.1),
    "bridged": contract.HeightMsg(1235, 20_600_000, NAN, False, 509.1, -86.0, True, True, 59.9, "no ball"),
    "all invalid": contract.HeightMsg(7, 116_667, NAN, False, NAN, NAN, False, False, 0.0, "camera moved"),
}


def test_contract_crc_check_value():
    assert contract.crc16(b"123456789") == 0x29B1


@pytest.mark.parametrize("vec", VECTORS["frames"], ids=lambda v: v["name"])
def test_contract_height_frame_matches_golden_bytes(vec):
    assert MSGS[vec["name"]].frame(vec["session"], vec["seq"]).hex() == vec["hex"]


def test_contract_receiver_resyncs_and_counts_crc_errors():
    rx = HeightReceiver()
    good = [MSGS["valid, filtered"].frame(5, s) for s in range(1, 4)]
    bad = bytearray(good[1])
    bad[-3] ^= 0xFF
    recs = rx.feed(b"\x00\xA5junk" + good[0] + bytes(bad) + good[2] + good[2])
    assert [r["seq"] for r in recs] == [1, 3]                  # corrupted dropped, repeat ignored
    assert rx.dec.crc_errors == 1 and rx.old_or_repeated == 1


def test_contract_json_height_and_flags():
    d = json.loads(MSGS["bridged"].json(0xABC, 42, 9))
    assert d["type"] == "height" and d["src"] == "m2" and d["session"] == 0xABC and d["t"] == 42
    assert d["raw_valid"] is False and d["raw_mm"] is None and d["filt_valid"] is True and d["bridged"] is True
    assert MSGS["bridged"].flags == contract.FLAG_FILT_VALID | contract.FLAG_BRIDGED

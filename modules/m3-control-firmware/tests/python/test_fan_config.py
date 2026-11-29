import struct

import pytest
from m3sim import contract as ct


GOLDEN = bytes.fromhex(
    "a55a11084433221107000000d2043702c40920032fc6"
)

VALUES = (1234, 567, 2500, 800)


def test_fan_config_golden_vector():
    payload = ct.pack(ct.FAN_CONFIG, *VALUES)

    frame = ct.encode_frame(
        ct.FAN_CONFIG,
        0x11223344,
        7,
        payload
    )

    assert len(payload) == 8
    assert len(frame) == 22
    assert frame == GOLDEN


def test_fan_config_decode():
    decoder = ct.Decoder()
    frames = decoder.feed(GOLDEN)

    assert len(frames) == 1

    frame = frames[0]

    assert frame.type == ct.FAN_CONFIG
    assert frame.session == 0x11223344
    assert frame.seq == 7

    values = ct.unpack(
        ct.FAN_CONFIG,
        frame.payload
    )

    assert values == VALUES


def test_fan_config_corrupted_crc():
    corrupted = bytearray(GOLDEN)
    corrupted[-1] ^= 0x01

    decoder = ct.Decoder()

    assert decoder.feed(corrupted) == []
    assert decoder.crc_errors == 1


def test_fan_config_wrong_length():
    for length in range(256):
        if length == 8:
            continue

        with pytest.raises(struct.error):
            ct.unpack(
                ct.FAN_CONFIG,
                bytes(length)
            )
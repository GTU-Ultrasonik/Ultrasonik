"""Unit tests of the JSON wire layer: every message survives encode and decode, and
malformed datagrams are rejected with a ``WireError`` instead of an unexpected exception."""

from __future__ import annotations

import json

import pytest

from ultrasonik_m4 import wire


def test_header_fields_are_the_documented_ones():
    message = json.loads(wire.encode_model_height(7, 1234, 512.4))
    assert message["type"] == "model_height"
    assert message["session"] == 7
    assert message["t"] == 1234
    assert isinstance(message["src"], str) and message["src"]


def test_target_points_round_trip():
    points = [
        wire.TargetPoint(1000 + 20 * index, 500.0 + 0.123 * index, -40 + index, index % 4)
        for index in range(11)
    ]
    decoded = wire.target_points_from(wire.parse(wire.encode_target_points(42, 1000, points)))
    assert decoded.header == wire.Header("target_points", wire.SRC_TRAJECTORY, 42, 1000)
    assert len(decoded.points) == 11
    for sent, received in zip(points, decoded.points, strict=True):
        assert received.t_ms == sent.t_ms
        assert received.height_mm == pytest.approx(sent.height_mm, abs=0.005)
        assert received.feed_forward_rpm == sent.feed_forward_rpm
        assert received.assist_level == sent.assist_level


def test_target_points_datagram_fits_the_size_limit():
    points = [wire.TargetPoint(4_000_000_000 + 20 * i, 999.99, -2000, 3) for i in range(11)]
    assert len(wire.encode_target_points(2**32 - 1, 4_000_000_000, points)) < 1200


def test_command_and_ack_round_trip():
    command = wire.command_from(wire.parse(wire.encode_command(5, 10, "frequency", 0.25, 77)))
    assert (command.parameter, command.value, command.request_id) == ("frequency", 0.25, 77)

    accepted = wire.ack_from(wire.parse(wire.encode_ack(9, 20, 77, True, applied=0.25)))
    assert accepted.accepted and accepted.applied == 0.25 and accepted.reason == ""
    assert accepted.request_id == 77

    refused = wire.ack_from(wire.parse(wire.encode_ack(9, 21, 78, False, reason="too fast")))
    assert not refused.accepted and refused.reason == "too fast" and refused.applied is None


def test_status_round_trip_keeps_integers_and_missing_values():
    datagram = wire.encode_status(
        3,
        500,
        state=wire.STATE_RUN,
        mode=wire.MODE_SINE,
        target_mm=499.6,
        height_mm=None,
        bottom_rpm=2840.4,
        bottom_power=660.2,
        top_power=400.0,
    )
    raw = json.loads(datagram)
    assert raw[wire.KEY_TARGET] == 500 and raw[wire.KEY_BOTTOM_RPM] == 2840
    status = wire.status_from(wire.parse(datagram))
    assert status.state == wire.STATE_RUN and status.mode == wire.MODE_SINE
    assert status.target_mm == 500.0 and status.height_mm is None
    assert status.bottom_rpm == 2840.0 and status.top_power == 400.0
    assert status.fault == 0 and status.game_phase is None and status.game_score is None


def test_model_height_is_sent_in_whole_millimetres():
    message = wire.model_height_from(wire.parse(wire.encode_model_height(1, 2, 512.6)))
    assert message.height_mm == 513.0


@pytest.mark.parametrize(
    "datagram",
    [
        b"",
        b"not json",
        b"\xff\xfe\x00",
        b"[1, 2, 3]",
        b'"text"',
        b'{"type": "command"}',
        b'{"type": "command", "src": "x", "session": 1.5, "t": 0}',
        b'{"type": "command", "src": "x", "session": true, "t": 0}',
        b'{"type": "command", "src": "", "session": 1, "t": 0}',
        b'{"type": 7, "src": "x", "session": 1, "t": 0}',
        b'{"type": "command", "src": "x", "session": 1, "t": "now"}',
        b"x" * (wire.MAX_DATAGRAM_BYTES + 1),
    ],
)
def test_malformed_datagrams_are_rejected(datagram):
    with pytest.raises(wire.WireError):
        wire.parse(datagram)


def test_messages_with_wrong_content_are_rejected():
    header = {"src": "x", "session": 1, "t": 0}
    wrong = [
        (wire.command_from, {"type": "ack", **header}),
        (wire.command_from, {"type": "command", **header, "param": "mode", "req": 1}),
        (wire.command_from, {"type": "command", **header, "param": "mode", "value": 1}),
        (wire.command_from, {"type": "command", **header, "param": "", "value": 1, "req": 1}),
        (wire.ack_from, {"type": "ack", **header, "req": 1, "result": "maybe"}),
        (wire.ack_from, {"type": "ack", **header, "req": 1, "result": "refused", "reason": 5}),
        (wire.status_from, {"type": "status", **header, "state": "run", "mode": "hold"}),
        (wire.target_points_from, {"type": "target_points", **header, "points": []}),
        (wire.target_points_from, {"type": "target_points", **header, "points": [1]}),
        (
            wire.target_points_from,
            {"type": "target_points", **header, "points": [{"t": 1, "h": "x", "ff": 0}]},
        ),
        (wire.model_height_from, {"type": "model_height", **header, "height": None}),
        (wire.model_height_from, {"type": "model_height", **header, "height": float("nan")}),
    ]
    for decode, message in wrong:
        with pytest.raises(wire.WireError):
            decode(message)


def test_not_a_number_is_never_encoded():
    with pytest.raises(ValueError):
        wire.encode_target_points(1, 0, [wire.TargetPoint(0, float("nan"), 0, 0)])

"""JSON messages that Module 4 sends and receives over UDP.

One message is one datagram. Every field name that M4 writes or reads is defined in this
file and nowhere else, so the rest of the code never touches a raw field name.

Names fixed by the project documentation (Section 2.3): the message types and the four
header fields ``type``, ``src``, ``session`` and ``t``. All other field names and value
spellings are provisional: the documentation gives the content of each message but not
the names. When the message contract is frozen, this module is replaced by a thin layer
over the contract's Python module and nothing else in M4 changes.

Units follow Section 2.2: height in mm, blower speed in rpm, blower power in per mille,
time in ms. Frequencies and ratios are decimals.
"""

from __future__ import annotations

import json
import math
from dataclasses import dataclass
from typing import Any

# --- Fixed by the documentation -------------------------------------------------------

KEY_TYPE = "type"
KEY_SRC = "src"
KEY_SESSION = "session"
KEY_T = "t"

TYPE_COMMAND = "command"
TYPE_ACK = "ack"
TYPE_STATUS = "status"
TYPE_TARGET_POINTS = "target_points"
TYPE_MODEL_HEIGHT = "model_height"
TYPE_HEIGHT = "height"

# --- Provisional until the contract freeze ---------------------------------------------

# Sender names of the two M4 programs.
SRC_TRAJECTORY = "m4_trajectory"
SRC_MODEL = "m4_model"

# target_points
KEY_POINTS = "points"
KEY_POINT_T = "t"
KEY_POINT_HEIGHT = "h"
KEY_POINT_FEED_FORWARD = "ff"
KEY_POINT_ASSIST = "assist"
# Decimal places of a target height. R4.1 asks for 0.1 mm, so whole millimetres are not enough.
TARGET_HEIGHT_DECIMALS = 2

# command and ack
KEY_PARAMETER = "param"
KEY_VALUE = "value"
KEY_REQUEST_ID = "req"
KEY_RESULT = "result"
KEY_APPLIED = "applied"
KEY_REASON = "reason"
RESULT_OK = "ok"
RESULT_REFUSED = "refused"

# Parameters of the trajectory generator (Section 7.2).
PARAM_MODE = "mode"
PARAM_CENTRE = "centre"
PARAM_UPPER_AMPLITUDE = "upper_amplitude"
PARAM_LOWER_AMPLITUDE = "lower_amplitude"
PARAM_FREQUENCY = "frequency"
PARAM_RISE_FALL_RATIO = "rise_fall_ratio"
PARAM_TOP_ASSIST = "top_assist"

MODE_HOLD = "hold"
MODE_SINE = "sine"
MODE_ASYMMETRIC = "asymmetric"
MODE_GAME = "game"

# status
KEY_STATE = "state"
KEY_MODE = "mode"
KEY_TARGET = "target"
KEY_HEIGHT_USED = "height"
KEY_BOTTOM_RPM = "bottom_rpm"
KEY_BOTTOM_POWER = "bottom_power"
KEY_TOP_POWER = "top_power"
KEY_GAME_PHASE = "game_phase"
KEY_GAME_SCORE = "game_score"
# Zone game (contract 1.1.0, game_out): the target zone and whether the ball is in it. Not yet
# in the status message of the contract; provisional names, written only when known.
KEY_GAME_ZONE = "game_zone"
KEY_GAME_IN_ZONE = "game_in_zone"
KEY_FAULT = "fault"

GAME_WAITING = "waiting"
GAME_COUNTDOWN = "countdown"
GAME_PLAYING = "playing"
GAME_OVER = "over"

STATE_IDLE = "idle"
STATE_LAUNCH = "launch"
STATE_RUN = "run"
STATE_FAULT = "fault"

# model_height
KEY_MODEL_HEIGHT = "height"

# height (sent by M2; M4 only writes it into synthetic session files)
KEY_HEIGHT_RAW = "raw"
KEY_HEIGHT_RAW_VALID = "raw_valid"
KEY_HEIGHT_FILTERED = "filtered"
KEY_HEIGHT_VELOCITY = "velocity"
KEY_HEIGHT_VALID = "valid"
KEY_HEIGHT_BRIDGED = "bridged"
KEY_HEIGHT_FRAME = "frame"
KEY_HEIGHT_CAPTURE_US = "capture_us"
KEY_HEIGHT_FPS = "fps"

# Largest datagram M4 accepts.
MAX_DATAGRAM_BYTES = 4096


class WireError(ValueError):
    """A datagram is not a valid message of the expected type."""


@dataclass(frozen=True)
class Header:
    """The four fields every message carries."""

    type: str
    src: str
    session: int
    t_ms: int


@dataclass(frozen=True)
class TargetPoint:
    """One target: where the ball should be at time ``t_ms`` of the sender's clock."""

    t_ms: int
    height_mm: float
    feed_forward_rpm: int
    assist_level: int


@dataclass(frozen=True)
class TargetPoints:
    header: Header
    points: tuple[TargetPoint, ...]


@dataclass(frozen=True)
class Command:
    header: Header
    parameter: str
    value: Any
    request_id: int


@dataclass(frozen=True)
class Ack:
    header: Header
    request_id: int
    accepted: bool
    applied: Any
    reason: str


@dataclass(frozen=True)
class Status:
    header: Header
    state: str
    mode: str
    target_mm: float | None
    height_mm: float | None
    bottom_rpm: float
    bottom_power: float
    top_power: float
    game_phase: str | None
    game_score: int | None
    fault: int
    game_zone: int | None = None
    game_in_zone: bool | None = None


@dataclass(frozen=True)
class ModelHeight:
    header: Header
    height_mm: float


# --- Encoding --------------------------------------------------------------------------


def _dump(message: dict[str, Any]) -> bytes:
    return json.dumps(message, separators=(",", ":"), allow_nan=False).encode("utf-8")


def _header_dict(message_type: str, src: str, session: int, t_ms: int) -> dict[str, Any]:
    return {KEY_TYPE: message_type, KEY_SRC: src, KEY_SESSION: int(session), KEY_T: int(t_ms)}


def target_points_dict(
    session: int, t_ms: int, points: list[TargetPoint] | tuple[TargetPoint, ...]
) -> dict[str, Any]:
    message = _header_dict(TYPE_TARGET_POINTS, SRC_TRAJECTORY, session, t_ms)
    message[KEY_POINTS] = [
        {
            KEY_POINT_T: int(point.t_ms),
            KEY_POINT_HEIGHT: round(float(point.height_mm), TARGET_HEIGHT_DECIMALS),
            KEY_POINT_FEED_FORWARD: int(point.feed_forward_rpm),
            KEY_POINT_ASSIST: int(point.assist_level),
        }
        for point in points
    ]
    return message


def encode_target_points(
    session: int, t_ms: int, points: list[TargetPoint] | tuple[TargetPoint, ...]
) -> bytes:
    return _dump(target_points_dict(session, t_ms, points))


def ack_dict(
    session: int,
    t_ms: int,
    request_id: int,
    accepted: bool,
    applied: Any = None,
    reason: str = "",
    src: str = SRC_TRAJECTORY,
) -> dict[str, Any]:
    message = _header_dict(TYPE_ACK, src, session, t_ms)
    message[KEY_REQUEST_ID] = int(request_id)
    message[KEY_RESULT] = RESULT_OK if accepted else RESULT_REFUSED
    if accepted:
        message[KEY_APPLIED] = applied
    else:
        message[KEY_REASON] = reason
    return message


def encode_ack(
    session: int,
    t_ms: int,
    request_id: int,
    accepted: bool,
    applied: Any = None,
    reason: str = "",
    src: str = SRC_TRAJECTORY,
) -> bytes:
    return _dump(ack_dict(session, t_ms, request_id, accepted, applied, reason, src))


def model_height_dict(session: int, t_ms: int, height_mm: float) -> dict[str, Any]:
    message = _header_dict(TYPE_MODEL_HEIGHT, SRC_MODEL, session, t_ms)
    message[KEY_MODEL_HEIGHT] = int(round(height_mm))
    return message


def encode_model_height(session: int, t_ms: int, height_mm: float) -> bytes:
    return _dump(model_height_dict(session, t_ms, height_mm))


def command_dict(
    session: int, t_ms: int, parameter: str, value: Any, request_id: int, src: str = "m5_gateway"
) -> dict[str, Any]:
    """Builds a ``command`` (used by the stand-in that plays the gateway)."""
    message = _header_dict(TYPE_COMMAND, src, session, t_ms)
    message[KEY_PARAMETER] = parameter
    message[KEY_VALUE] = value
    message[KEY_REQUEST_ID] = int(request_id)
    return message


def encode_command(
    session: int, t_ms: int, parameter: str, value: Any, request_id: int, src: str = "m5_gateway"
) -> bytes:
    return _dump(command_dict(session, t_ms, parameter, value, request_id, src))


def status_dict(
    session: int,
    t_ms: int,
    *,
    state: str,
    mode: str,
    target_mm: float | None,
    height_mm: float | None,
    bottom_rpm: float,
    bottom_power: float,
    top_power: float,
    game_phase: str | None = None,
    game_score: int | None = None,
    fault: int = 0,
    src: str = "m3_control",
    game_zone: int | None = None,
    game_in_zone: bool | None = None,
) -> dict[str, Any]:
    """Builds a ``status`` (used by the stand-ins that play the control board)."""
    message = _header_dict(TYPE_STATUS, src, session, t_ms)
    message[KEY_STATE] = state
    message[KEY_MODE] = mode
    message[KEY_TARGET] = None if target_mm is None else int(round(target_mm))
    message[KEY_HEIGHT_USED] = None if height_mm is None else int(round(height_mm))
    message[KEY_BOTTOM_RPM] = int(round(bottom_rpm))
    message[KEY_BOTTOM_POWER] = int(round(bottom_power))
    message[KEY_TOP_POWER] = int(round(top_power))
    message[KEY_GAME_PHASE] = game_phase
    message[KEY_GAME_SCORE] = game_score
    message[KEY_FAULT] = int(fault)
    if game_zone is not None:
        message[KEY_GAME_ZONE] = int(game_zone)
    if game_in_zone is not None:
        message[KEY_GAME_IN_ZONE] = bool(game_in_zone)
    return message


def encode_status(session: int, t_ms: int, **fields: Any) -> bytes:
    return _dump(status_dict(session, t_ms, **fields))


def height_dict(
    session: int,
    t_ms: int,
    *,
    raw_mm: float,
    filtered_mm: float,
    velocity_mm_s: float,
    valid: bool,
    frame: int,
    capture_us: int,
    fps: float,
    bridged: bool = False,
    src: str = "m2_vision",
) -> dict[str, Any]:
    """Builds a ``height`` (used only to write synthetic session files)."""
    message = _header_dict(TYPE_HEIGHT, src, session, t_ms)
    message[KEY_HEIGHT_RAW] = int(round(raw_mm))
    message[KEY_HEIGHT_RAW_VALID] = bool(valid)
    message[KEY_HEIGHT_FILTERED] = int(round(filtered_mm))
    message[KEY_HEIGHT_VELOCITY] = int(round(velocity_mm_s))
    message[KEY_HEIGHT_VALID] = bool(valid)
    message[KEY_HEIGHT_BRIDGED] = bool(bridged)
    message[KEY_HEIGHT_FRAME] = int(frame)
    message[KEY_HEIGHT_CAPTURE_US] = int(capture_us)
    message[KEY_HEIGHT_FPS] = round(float(fps), 1)
    return message


def encode(message: dict[str, Any]) -> bytes:
    """Encodes an already built message dictionary."""
    return _dump(message)


# --- Decoding --------------------------------------------------------------------------


def _is_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _need_number(message: dict[str, Any], key: str) -> float:
    value = message.get(key)
    if not _is_number(value):
        raise WireError(f"field '{key}' must be a number")
    return float(value)


def _need_int(message: dict[str, Any], key: str) -> int:
    value = message.get(key)
    if isinstance(value, bool) or not isinstance(value, int):
        raise WireError(f"field '{key}' must be an integer")
    return value


def _need_str(message: dict[str, Any], key: str) -> str:
    value = message.get(key)
    if not isinstance(value, str) or not value:
        raise WireError(f"field '{key}' must be a non-empty string")
    return value


def _optional_number(message: dict[str, Any], key: str) -> float | None:
    value = message.get(key)
    if value is None:
        return None
    if not _is_number(value):
        raise WireError(f"field '{key}' must be a number or null")
    return float(value)


def parse(datagram: bytes) -> dict[str, Any]:
    """Parses one datagram into a dictionary and checks the four header fields."""
    if len(datagram) > MAX_DATAGRAM_BYTES:
        raise WireError(f"datagram of {len(datagram)} bytes is too long")
    try:
        message = json.loads(datagram.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise WireError(f"not valid JSON: {error}") from error
    if not isinstance(message, dict):
        raise WireError("a message must be a JSON object")
    header_of(message)
    return message


def header_of(message: dict[str, Any]) -> Header:
    return Header(
        type=_need_str(message, KEY_TYPE),
        src=_need_str(message, KEY_SRC),
        session=_need_int(message, KEY_SESSION),
        t_ms=_need_int(message, KEY_T),
    )


def _expect_type(message: dict[str, Any], expected: str) -> Header:
    header = header_of(message)
    if header.type != expected:
        raise WireError(f"expected type '{expected}', got '{header.type}'")
    return header


def command_from(message: dict[str, Any]) -> Command:
    header = _expect_type(message, TYPE_COMMAND)
    if KEY_VALUE not in message:
        raise WireError(f"field '{KEY_VALUE}' is missing")
    return Command(
        header=header,
        parameter=_need_str(message, KEY_PARAMETER),
        value=message[KEY_VALUE],
        request_id=_need_int(message, KEY_REQUEST_ID),
    )


def ack_from(message: dict[str, Any]) -> Ack:
    header = _expect_type(message, TYPE_ACK)
    result = _need_str(message, KEY_RESULT)
    if result not in (RESULT_OK, RESULT_REFUSED):
        raise WireError(f"field '{KEY_RESULT}' has unknown value '{result}'")
    reason = message.get(KEY_REASON, "")
    if not isinstance(reason, str):
        raise WireError(f"field '{KEY_REASON}' must be a string")
    return Ack(
        header=header,
        request_id=_need_int(message, KEY_REQUEST_ID),
        accepted=result == RESULT_OK,
        applied=message.get(KEY_APPLIED),
        reason=reason,
    )


def status_from(message: dict[str, Any]) -> Status:
    header = _expect_type(message, TYPE_STATUS)
    game_phase = message.get(KEY_GAME_PHASE)
    if game_phase is not None and not isinstance(game_phase, str):
        raise WireError(f"field '{KEY_GAME_PHASE}' must be a string or null")
    game_score = message.get(KEY_GAME_SCORE)
    if game_score is not None and (isinstance(game_score, bool) or not isinstance(game_score, int)):
        raise WireError(f"field '{KEY_GAME_SCORE}' must be an integer or null")
    fault = message.get(KEY_FAULT, 0)
    if isinstance(fault, bool) or not isinstance(fault, int):
        raise WireError(f"field '{KEY_FAULT}' must be an integer")
    game_zone = message.get(KEY_GAME_ZONE)
    if game_zone is not None and (isinstance(game_zone, bool) or not isinstance(game_zone, int)):
        raise WireError(f"field '{KEY_GAME_ZONE}' must be an integer or null")
    game_in_zone = message.get(KEY_GAME_IN_ZONE)
    if game_in_zone is not None and not isinstance(game_in_zone, bool):
        raise WireError(f"field '{KEY_GAME_IN_ZONE}' must be true, false or null")
    return Status(
        header=header,
        state=_need_str(message, KEY_STATE),
        mode=_need_str(message, KEY_MODE),
        target_mm=_optional_number(message, KEY_TARGET),
        height_mm=_optional_number(message, KEY_HEIGHT_USED),
        bottom_rpm=_need_number(message, KEY_BOTTOM_RPM),
        bottom_power=_need_number(message, KEY_BOTTOM_POWER),
        top_power=_need_number(message, KEY_TOP_POWER),
        game_phase=game_phase,
        game_score=game_score,
        fault=fault,
        game_zone=game_zone,
        game_in_zone=game_in_zone,
    )


def target_points_from(message: dict[str, Any]) -> TargetPoints:
    header = _expect_type(message, TYPE_TARGET_POINTS)
    raw_points = message.get(KEY_POINTS)
    if not isinstance(raw_points, list) or not raw_points:
        raise WireError(f"field '{KEY_POINTS}' must be a non-empty list")
    points = []
    for raw in raw_points:
        if not isinstance(raw, dict):
            raise WireError("a target point must be a JSON object")
        points.append(
            TargetPoint(
                t_ms=_need_int(raw, KEY_POINT_T),
                height_mm=_need_number(raw, KEY_POINT_HEIGHT),
                feed_forward_rpm=_need_int(raw, KEY_POINT_FEED_FORWARD),
                assist_level=_need_int(raw, KEY_POINT_ASSIST),
            )
        )
    return TargetPoints(header=header, points=tuple(points))


def model_height_from(message: dict[str, Any]) -> ModelHeight:
    header = _expect_type(message, TYPE_MODEL_HEIGHT)
    return ModelHeight(header=header, height_mm=_need_number(message, KEY_MODEL_HEIGHT))

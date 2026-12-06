"""Binary serial frames (Section 2.3 of the project documentation).

Frame: A5 5A | type u8 | len u8 | session u32 | seq u32 | payload | crc u16
All multi-byte fields little-endian. CRC-16/CCITT-FALSE over type..payload.
Byte-for-byte identical to cpp/ultrasonik_contract.h (checked by the test vectors).
"""
from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Any

from .spec import ContractError, load

START = b"\xA5\x5A"
HEADER_LEN = 10
MAX_PAYLOAD = 255

_WIRE = {"u8": "B", "i8": "b", "u16": "H", "i16": "h", "u32": "I", "i32": "i", "u64": "Q", "i64": "q"}
_RANGE = {
    "u8": (0, 0xFF), "i8": (-0x80, 0x7F), "u16": (0, 0xFFFF), "i16": (-0x8000, 0x7FFF),
    "u32": (0, 0xFFFFFFFF), "i32": (-0x80000000, 0x7FFFFFFF),
    "u64": (0, 0xFFFFFFFFFFFFFFFF), "i64": (-(1 << 63), (1 << 63) - 1),
}


@dataclass(frozen=True)
class MessageDef:
    name: str
    type: int
    length: int
    fields: tuple[dict[str, Any], ...]
    fmt: str


def _build_defs() -> tuple[dict[str, MessageDef], dict[int, MessageDef]]:
    by_name: dict[str, MessageDef] = {}
    for name, m in load()["serial"]["messages"].items():
        fmt = "<" + "".join(_WIRE[f["wire"]] for f in m["fields"])
        if struct.calcsize(fmt) != m["len"]:
            raise ContractError(f"{name}: declared len {m['len']} != layout {struct.calcsize(fmt)}")
        by_name[name] = MessageDef(name, m["type"], m["len"], tuple(m["fields"]), fmt)
    return by_name, {d.type: d for d in by_name.values()}


MESSAGES, MESSAGES_BY_TYPE = _build_defs()

HEIGHT = MESSAGES["height"].type
FAN_CMD = MESSAGES["fan_cmd"].type
FAN_CONFIG = MESSAGES["fan_config"].type
FAN_STATE = MESSAGES["fan_state"].type
GAME_IN = MESSAGES["game_in"].type
GAME_OUT = MESSAGES["game_out"].type
SIM_CTRL = MESSAGES["sim_ctrl"].type  # M1-local test frame (simulated-blower builds only)

HFLAG_RAW_VALID = 0x01
HFLAG_FILT_VALID = 0x02
HFLAG_BRIDGED = 0x04
FCMD_ENABLE = 0x01
FCMD_REARM = 0x02
FCMD_BENCH = 0x04  # M1-local: characterization tool only, bottom_rpm carries power in per mille
SIM_ESTOP, SIM_NO_SIGNAL, SIM_STALL, SIM_FREEZE = 0x01, 0x02, 0x04, 0x08
BALL_INVALID = -32768


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def _definition(msg: str | int) -> MessageDef:
    d = MESSAGES.get(msg) if isinstance(msg, str) else MESSAGES_BY_TYPE.get(msg)
    if d is None:
        raise ContractError(f"unknown serial message {msg!r}")
    return d


def pack_payload(msg: str | int, fields: dict[str, int]) -> bytes:
    """Packs a payload from a field dict; every field is required and range-checked."""
    d = _definition(msg)
    values = []
    for f in d.fields:
        if f["name"] not in fields:
            raise ContractError(f"{d.name}: missing field {f['name']}")
        v = fields[f["name"]]
        if isinstance(v, bool):
            v = int(v)
        if not isinstance(v, int):
            raise ContractError(f"{d.name}.{f['name']}: integer expected, got {v!r}")
        lo, hi = _RANGE[f["wire"]]
        if not lo <= v <= hi:
            raise ContractError(f"{d.name}.{f['name']}: {v} does not fit {f['wire']}")
        values.append(v)
    extra = set(fields) - {f["name"] for f in d.fields}
    if extra:
        raise ContractError(f"{d.name}: unknown fields {sorted(extra)}")
    return struct.pack(d.fmt, *values)


def unpack_payload(msg: str | int, payload: bytes) -> dict[str, int]:
    d = _definition(msg)
    if len(payload) != d.length:
        raise ContractError(f"{d.name}: payload length {len(payload)} != {d.length}")
    return dict(zip((f["name"] for f in d.fields), struct.unpack(d.fmt, payload)))


def encode_frame(msg_type: int, session: int, seq: int, payload: bytes) -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ContractError("payload too long")
    if not (0 <= msg_type <= 0xFF and 0 <= session <= 0xFFFFFFFF and 0 <= seq <= 0xFFFFFFFF):
        raise ContractError("type/session/seq out of range")
    body = struct.pack("<BBII", msg_type, len(payload), session, seq) + payload
    return START + body + struct.pack("<H", crc16(body))


def encode(msg: str | int, session: int, seq: int, fields: dict[str, int]) -> bytes:
    d = _definition(msg)
    return encode_frame(d.type, session, seq, pack_payload(d.name, fields))


@dataclass
class Frame:
    type: int
    session: int
    seq: int
    payload: bytes

    @property
    def name(self) -> str | None:
        d = MESSAGES_BY_TYPE.get(self.type)
        return d.name if d else None

    def fields(self) -> dict[str, int]:
        return unpack_payload(self.type, self.payload)


class Decoder:
    """Streaming decoder. Resynchronises on the start bytes; a frame with a wrong
    CRC is dropped and counted, and the search restarts one byte after its start,
    so a corrupted length byte can never swallow the following good frames."""

    def __init__(self) -> None:
        self.buf = bytearray()
        self.crc_errors = 0
        self.frames_ok = 0

    def feed(self, data: bytes) -> list[Frame]:
        self.buf += data
        out: list[Frame] = []
        while True:
            i = self.buf.find(START)
            if i < 0:
                self.buf = self.buf[-1:] if self.buf[-1:] == b"\xA5" else bytearray()
                return out
            del self.buf[:i]
            if len(self.buf) < 2 + HEADER_LEN:
                return out
            length = self.buf[3]
            total = 2 + HEADER_LEN + length + 2
            if len(self.buf) < total:
                return out
            body = bytes(self.buf[2:2 + HEADER_LEN + length])
            (crc_rx,) = struct.unpack("<H", self.buf[total - 2:total])
            if crc16(body) != crc_rx:
                self.crc_errors += 1
                del self.buf[:1]
                continue
            t, _, session, seq = struct.unpack("<BBII", body[:HEADER_LEN])
            out.append(Frame(t, session, seq, body[HEADER_LEN:]))
            self.frames_ok += 1
            del self.buf[:total]


class SeqTracker:
    """Per sender: accept only newer sequence numbers within a session; a new
    session id restarts the numbering. Returns "new", "new_session" or "old"."""

    def __init__(self) -> None:
        self.session: int | None = None
        self.last = -1

    def accept(self, session: int, seq: int) -> str:
        if session != self.session:
            self.session, self.last = session, seq
            return "new_session"
        if seq <= self.last:
            return "old"
        self.last = seq
        return "new"

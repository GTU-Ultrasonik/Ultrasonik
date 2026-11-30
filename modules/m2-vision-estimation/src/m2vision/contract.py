"""Message contract as far as M2 uses it (Section 2.3).

The frame format is exactly as documented. The `height` PAYLOAD layout and the
JSON field names are PROVISIONAL until M5 freezes the shared contract (issue #1);
they match the layout M3 already decodes (modules/m3-control-firmware,
src/core/contract/m3_contract.h, CT_HEIGHT) so the two modules can be joined
without changes. This file is M2's own copy: no module imports another's code.

Frame: A5 5A | type(1) | len(1) | session(4) | seq(4) | payload | crc(2), little-endian.
CRC-16/CCITT-FALSE over type..payload; check value of b"123456789" is 0x29B1.
"""
from __future__ import annotations

import json
import os
import struct
from dataclasses import dataclass

START = b"\xA5\x5A"
HEADER_LEN = 10
TYPE_HEIGHT = 0x01

# height payload (PROVISIONAL, same as M3's CT_HEIGHT):
# raw_mm int16, filt_mm int16, vel_mm_s int16, flags uint8, frame_no uint32,
# capture_us uint64, fps_x10 uint16  -> 21 bytes
HEIGHT_FMT = "<hhhBIQH"
HEIGHT_LEN = struct.calcsize(HEIGHT_FMT)
FLAG_RAW_VALID = 0x01
FLAG_FILT_VALID = 0x02
FLAG_BRIDGED = 0x04


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def encode_frame(msg_type: int, session: int, seq: int, payload: bytes) -> bytes:
    if len(payload) > 255:
        raise ValueError("payload too long")
    body = struct.pack("<BBII", msg_type, len(payload), session & 0xFFFFFFFF, seq & 0xFFFFFFFF) + payload
    return START + body + struct.pack("<H", crc16(body))


def new_session_id() -> int:
    """Random 32-bit session id from the operating system (Section 2.3, restarts)."""
    return int.from_bytes(os.urandom(4), "little") or 1


def _i16(v: float) -> int:
    return max(-32768, min(32767, int(round(v))))


@dataclass
class HeightMsg:
    """One height message per frame (Section 5.2)."""

    frame_no: int
    capture_us: int
    raw_mm: float
    raw_valid: bool
    filt_mm: float
    vel_mm_s: float
    filt_valid: bool
    bridged: bool
    fps: float
    reason: str = ""          # why raw is invalid (diagnostic, JSON only)

    @property
    def flags(self) -> int:
        return ((FLAG_RAW_VALID if self.raw_valid else 0)
                | (FLAG_FILT_VALID if self.filt_valid else 0)
                | (FLAG_BRIDGED if self.bridged else 0))

    def payload(self) -> bytes:
        return struct.pack(HEIGHT_FMT,
                           _i16(self.raw_mm if self.raw_valid else 0),
                           _i16(self.filt_mm if self.filt_valid else 0),
                           _i16(self.vel_mm_s if self.filt_valid else 0),
                           self.flags,
                           self.frame_no & 0xFFFFFFFF,
                           max(0, int(self.capture_us)),
                           max(0, min(65535, int(round(self.fps * 10)))))

    def frame(self, session: int, seq: int) -> bytes:
        return encode_frame(TYPE_HEIGHT, session, seq, self.payload())

    def json(self, session: int, t_ms: int, seq: int) -> bytes:
        d = {"type": "height", "src": "m2", "session": session, "t": t_ms, "seq": seq,
             "frame": self.frame_no, "capture_us": int(self.capture_us),
             "raw_mm": round(self.raw_mm, 1) if self.raw_valid else None, "raw_valid": self.raw_valid,
             "filt_mm": round(self.filt_mm, 1) if self.filt_valid else None,
             "vel_mm_s": round(self.vel_mm_s, 1) if self.filt_valid else None,
             "filt_valid": self.filt_valid, "bridged": self.bridged, "fps": round(self.fps, 1)}
        if self.reason:
            d["reason"] = self.reason
        return json.dumps(d, separators=(",", ":")).encode()


def unpack_height(payload: bytes) -> dict:
    raw, filt, vel, flags, frame_no, cap_us, fps10 = struct.unpack(HEIGHT_FMT, payload)
    return {"raw_mm": raw, "filt_mm": filt, "vel_mm_s": vel, "flags": flags, "frame_no": frame_no,
            "capture_us": cap_us, "fps": fps10 / 10.0,
            "raw_valid": bool(flags & FLAG_RAW_VALID), "filt_valid": bool(flags & FLAG_FILT_VALID),
            "bridged": bool(flags & FLAG_BRIDGED)}


@dataclass
class Frame:
    type: int
    session: int
    seq: int
    payload: bytes


class Decoder:
    """Streaming frame decoder (used by the stand-in receiver that plays M3)."""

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
            total = 2 + HEADER_LEN + self.buf[3] + 2
            if len(self.buf) < total:
                return out
            body = bytes(self.buf[2:total - 2])
            (crc_rx,) = struct.unpack("<H", self.buf[total - 2:total])
            if crc16(body) != crc_rx:
                self.crc_errors += 1
                del self.buf[:2]
                continue
            t, _, session, seq = struct.unpack("<BBII", body[:HEADER_LEN])
            out.append(Frame(t, session, seq, body[HEADER_LEN:]))
            self.frames_ok += 1
            del self.buf[:total]


# ---- commands (UDP JSON, PROVISIONAL field names, same style as M3) ----
#   {"type":"command","src":"m5","session":7,"t":1234,"request_id":12,
#    "cmd":"set","param":"threshold"|"filter_strength","value":0.6}
#   {"type":"command", ..., "cmd":"recalibrate"}
#   ack {"type":"ack","src":"m2","session":..,"t":..,"request_id":12,"cmd":"set",
#        "ok":true,"param":"filter_strength","applied":0.6,"reason":"ok"}

PARAM_LIMITS = {
    "threshold": (30.0, 250.0, True),        # detection threshold, grey level (integer)
    "filter_strength": (0.0, 1.0, False),    # 0 = fastest, 1 = smoothest
}


@dataclass
class Command:
    request_id: int
    cmd: str
    session: int = 0
    param: str | None = None
    value: float | None = None
    error: str | None = None


def parse_command(data: bytes) -> Command:
    try:
        d = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return Command(-1, "", error="bad json")
    if not isinstance(d, dict) or d.get("type") != "command":
        return Command(-1, "", error="not a command")
    rid = d.get("request_id")
    if not isinstance(rid, int) or isinstance(rid, bool):
        return Command(-1, str(d.get("cmd", "")), error="missing request_id")
    cmd = d.get("cmd")
    session = d.get("session") if isinstance(d.get("session"), int) else 0
    if cmd == "recalibrate":
        return Command(rid, cmd, session)
    if cmd != "set":
        return Command(rid, str(cmd), session, error="unknown command")
    param, value = d.get("param"), d.get("value")
    if param not in PARAM_LIMITS:
        return Command(rid, cmd, session, param=str(param), error="unknown parameter")
    if not isinstance(value, (int, float)) or isinstance(value, bool) or value != value:
        return Command(rid, cmd, session, param=param, error="value is not a number")
    lo, hi, _ = PARAM_LIMITS[param]
    if not lo <= float(value) <= hi:
        return Command(rid, cmd, session, param=param, value=float(value), error=f"out of range {lo:g}..{hi:g}")
    return Command(rid, cmd, session, param=param, value=float(value))


def ack_json(cmd: Command, session: int, t_ms: int, ok: bool, applied=None, reason: str = "ok") -> bytes:
    d = {"type": "ack", "src": "m2", "session": session, "t": t_ms, "request_id": cmd.request_id,
         "cmd": cmd.cmd, "ok": ok, "param": cmd.param, "applied": applied, "reason": reason}
    return json.dumps(d, separators=(",", ":")).encode()

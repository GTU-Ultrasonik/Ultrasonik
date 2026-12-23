"""Talking to the blower controller from the computer: frames, links and a stand-in M3.

Two links with the same interface, so every tool works the same on both:

    VirtualBoard()          the virtual board (standins/vboard): the real C core and the
                            simulated blower, in simulated time (fast, no hardware)
    SerialBoard("COM7")     a real board over a serial port, in real time: the esp32 build
                            on Serial2 through a USB-UART adapter, or the esp32_simblower
                            build on its USB serial

M3Player plays M3: its own random session id, a new sequence number on every frame,
fan_cmd every 10 ms, the re-arm handshake, and fan_state decoding.

Frame layouts are PROVISIONAL and the same as M3's (src/core/contract/m1_contract.h).
"""
from __future__ import annotations

import os
import struct
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

MODULE = Path(__file__).resolve().parents[1]

START = b"\xA5\x5A"
FAN_CMD, FAN_CONFIG, FAN_STATE, SIM_CTRL = 0x10, 0x11, 0x12, 0x7F
FCMD_ENABLE, FCMD_REARM, FCMD_BENCH = 0x01, 0x02, 0x04
SIM_ESTOP, SIM_NO_SIGNAL, SIM_STALL, SIM_FREEZE = 0x01, 0x02, 0x04, 0x08
STATES = {0: "off", 1: "armed", 2: "run", 3: "fault", 4: "estop"}
FAULTS = {0: "none", 1: "link lost", 2: "no speed at start", 3: "speed lost", 4: "E-stop", 5: "power-up",
          6: "self-check", 7: "new M3 session"}          # contract 1.2.0
RPM_MAX = 6000
POWER_MAX_PM = 900


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def encode(msg_type: int, session: int, seq: int, payload: bytes) -> bytes:
    body = struct.pack("<BBII", msg_type, len(payload), session & 0xFFFFFFFF, seq & 0xFFFFFFFF) + payload
    return START + body + struct.pack("<H", crc16(body))


@dataclass
class FanState:
    t_s: float           # board time (virtual) or receive time (serial), seconds
    rpm: int
    bottom_pm: int
    top_pm: int
    state: int
    fault: int
    echo_seq: int
    session: int

    @property
    def state_name(self) -> str:
        return STATES.get(self.state, str(self.state))


class Decoder:
    def __init__(self) -> None:
        self.buf = bytearray()
        self.crc_errors = 0

    def feed(self, data: bytes):
        self.buf += data
        while True:
            i = self.buf.find(START)
            if i < 0:
                self.buf = self.buf[-1:] if self.buf[-1:] == b"\xA5" else bytearray()
                return
            del self.buf[:i]
            if len(self.buf) < 12:
                return
            total = 2 + 10 + self.buf[3] + 2
            if len(self.buf) < total:
                return
            body = bytes(self.buf[2:total - 2])
            if crc16(body) != struct.unpack("<H", self.buf[total - 2:total])[0]:
                self.crc_errors += 1
                del self.buf[:2]
                continue
            t, n, session, seq = struct.unpack("<BBII", body[:10])
            del self.buf[:total]
            yield t, session, seq, body[10:10 + n]


# ---------------------------------------------------------------- links

def build_vboard(force: bool = False) -> Path:
    """Compile the virtual board with gcc (Windows: MinGW-w64) from the module sources."""
    exe = MODULE / ("vboard.exe" if os.name == "nt" else "vboard")
    srcs = [MODULE / "standins/vboard/vboard.c", MODULE / "src/core/contract/m1_contract.c",
            *sorted((MODULE / "src/core/m1_core").glob("m1_*.c")), MODULE / "src/core/m1_bench/m1_bench.c"]
    if not force and exe.exists() and all(exe.stat().st_mtime >= s.stat().st_mtime for s in srcs):
        return exe
    inc = [f"-I{MODULE / d}" for d in ("src/core/contract", "src/core/m1_core", "src/core/m1_bench")]
    subprocess.run(["gcc", "-O2", "-std=gnu11", *inc, *map(str, srcs), "-lm", "-o", str(exe)], check=True)
    return exe


class VirtualBoard:
    """The virtual board in simulated time: each cycle() is exactly 10 ms of board time."""

    realtime = False

    def __init__(self, gain: float = 1.0) -> None:
        self.p = subprocess.Popen([str(build_vboard())], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.dec = Decoder()
        self.sim_flags = 0
        self.outputs = (0, 0, 0)
        if gain != 1.0:
            self.set_sim(0, gain)

    def _rec(self, kind: int, data: bytes) -> None:
        self.p.stdin.write(struct.pack("<BH", kind, len(data)) + data)

    def set_sim(self, flags: int, gain: float = 0.0) -> None:
        self.sim_flags = flags
        self._rec(1, struct.pack("<BH", flags, int(round(gain * 1000))))

    def cycle(self, data: bytes, ms: int = 10) -> list[FanState]:
        if data:
            self._rec(0, data)
        self._rec(2, struct.pack("<H", ms))
        self.p.stdin.flush()
        now_ms, n = struct.unpack("<IH", self._read(6))
        raw = self._read(n)
        flags, pm, rpm = struct.unpack("<BHH", self._read(5))
        self.outputs = (flags, pm, rpm)
        return _states(self.dec, raw, now_ms / 1000.0)

    def _read(self, n: int) -> bytes:
        out = b""
        while len(out) < n:
            chunk = self.p.stdout.read(n - len(out))
            if not chunk:
                raise RuntimeError("virtual board stopped")
            out += chunk
        return out

    def close(self) -> None:
        try:
            self._rec(9, b"")
            self.p.stdin.flush()
            self.p.wait(2)
        except (OSError, subprocess.TimeoutExpired):
            self.p.kill()


class SerialBoard:
    """A real board in real time: cycle() sends, then waits for the next 10 ms tick."""

    realtime = True

    def __init__(self, port: str, baud: int = 115200, session: int | None = None) -> None:
        import serial

        self.ser = serial.serial_for_url(port, baudrate=baud, timeout=0)
        time.sleep(0.1)
        self.ser.reset_input_buffer()
        self.dec = Decoder()
        self.t0 = time.monotonic()
        self.next = self.t0
        self.session = session
        self.seq = 0

    def set_sim(self, flags: int, gain: float = 0.0) -> None:
        """Only the esp32_simblower build acts on this (M1-local test frame)."""
        self.seq += 1
        self.pending_sim = encode(SIM_CTRL, self.session or 0x51A1, self.seq, bytes([flags]))

    def cycle(self, data: bytes, ms: int = 10) -> list[FanState]:
        sim = getattr(self, "pending_sim", b"")
        self.pending_sim = b""
        if data or sim:
            self.ser.write(sim + data)
        self.next += ms / 1000.0
        while time.monotonic() < self.next:
            time.sleep(0.0005)
        return _states(self.dec, self.ser.read(self.ser.in_waiting or 0), time.monotonic() - self.t0)

    def close(self) -> None:
        self.ser.close()


def _states(dec: Decoder, raw: bytes, t_s: float) -> list[FanState]:
    out = []
    for t, session, _seq, p in dec.feed(raw):
        if t == FAN_STATE and len(p) == 12:
            rpm, bpm, tpm, st, fault, echo = struct.unpack("<HHHBBI", p)
            out.append(FanState(t_s, rpm, bpm, tpm, st, fault, echo, session))
    return out


# ---------------------------------------------------------------- stand-in M3

class M3Player:
    """Plays M3 towards the blower controller: fan_cmd every 10 ms, re-arm, settings."""

    def __init__(self, link, on_sample=None) -> None:
        self.link = link
        self.session = int.from_bytes(os.urandom(4), "little") or 1
        if isinstance(link, SerialBoard):
            link.session = self.session
        self.seq = 0
        self.last: FanState | None = None
        self.on_sample = on_sample          # called with (cmd dict, FanState) for every fan_state
        self.t = 0.0

    def _next(self) -> int:
        if isinstance(self.link, SerialBoard):
            self.seq = max(self.seq, self.link.seq)     # set_sim may have used a number
        self.seq += 1
        if isinstance(self.link, SerialBoard):
            self.link.seq = self.seq
        return self.seq

    def frame_cmd(self, rpm: int, top: int = 0, flags: int = FCMD_ENABLE) -> bytes:
        return encode(FAN_CMD, self.session, self._next(), struct.pack("<HBB", int(rpm) & 0xFFFF, top, flags))

    def config(self, kp: float, ki: float, rate_rpm_s: int = 20000, power_limit_pm: int = POWER_MAX_PM) -> None:
        payload = struct.pack("<HHHH", int(kp * 1000), int(ki * 1000), rate_rpm_s, power_limit_pm)
        self.step(encode(FAN_CONFIG, self.session, self._next(), payload), {})

    def step(self, data: bytes, cmd: dict) -> list[FanState]:
        states = self.link.cycle(data)
        for s in states:
            self.last = s
            if self.on_sample:
                self.on_sample(cmd, s)
        return states

    def send(self, rpm: int = 0, top: int = 0, flags: int = FCMD_ENABLE) -> list[FanState]:
        return self.step(self.frame_cmd(rpm, top, flags), {"rpm": rpm, "top": top, "flags": flags})

    def silent(self, seconds: float) -> None:
        """M3 says nothing (link loss)."""
        for _ in range(int(round(seconds * 100))):
            self.step(b"", {"rpm": 0, "top": 0, "flags": 0})

    def rearm(self, timeout_s: float = 1.0) -> bool:
        for _ in range(int(timeout_s * 100)):
            self.send(0, 0, FCMD_REARM)
            if self.last and self.last.state == 1:
                return True
        return False

    def hold(self, rpm: int, seconds: float, top: int = 0, bench: bool = False) -> list[FanState]:
        out = []
        flags = FCMD_ENABLE | (FCMD_BENCH if bench else 0)
        for _ in range(int(round(seconds * 100))):
            out += self.send(rpm, top, flags)
        return out

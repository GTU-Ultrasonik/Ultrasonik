"""Hardware-in-the-loop simulator: plays M1, M2, M4 and the M5 operator for the control board.

    python standins/hil/hil_sim.py --scenario hold                      # real board: serial ports + UDP
    python standins/hil/hil_sim.py --scenario hold --virtual ./vboard   # no board (CI, R3.13)

Real board wiring (copy config/hil_config.example.json to config/hil_config.json, set ports and IP):
    height_port : the control board's USB (it reads height here)
    m1_port     : USB-UART adapter on the board's Serial2 (GPIO16/17): fan_cmd in, fan_state out
    game_port   : second USB-UART adapter on the board's Serial1 (GPIO26 RX / GPIO27 TX):
                  game_in in, game_out out (scenario game only)
    board_ip    : the board on the rig Wi-Fi; commands and target_points go to board_ip:5005,
                  acks and status come back to this computer on hil_udp_port (5010, as the gateway)

--virtual runs standins/vboard/vboard.c instead: the same m3_core + contract + net code as the
firmware, fed through stdin/stdout in lock-step with a simulated 1 ms clock.
Everything on this side (plant, M1, camera, operator, M4, framing, metrics) is
identical in both modes; only the links and the clock differ.

Every run starts the board the normal way: Reset, then Start (retried until the ack
says ok), as JSON commands. The simulator knows the true ball height, so error and
oscillation are measured exactly. Each run writes a CSV log and prints a JSON summary.

Scenarios:
    hold         hold the board's target; mean error and peak-to-peak after --settle
    step         launch to --target, move to --step-from at --move-at, then the measured
                 step to --step-to at --settle: overshoot, settling time, then error (T3.8)
    camera_loss, bridged_only, m1_fault, estop, fan_state_lost
                 hold, then the failure at --fault-at; cleared 1 s later, Reset/Start 1 s
                 after that: time to Fault, cause, Fault kept until Reset (R3.5, R3.6, R3.11)
    targets      M4 sends a wave as target_points (30 Hz, 200 ms ahead, own clock,
                 random network delay up to --max-delay); tracking error after --settle (R3.7)
    manual       control panel (--plot): Reset/Start/Stop, hold level from the M4 stand-in
                 (slider, Up/Down), failure switches; runs until the window is closed
    commands     hold, then live changes: a valid gain, a safety limit, an out-of-range
                 value and a mode change while flying; the acks are checked (R3.10)
    game         a script plays the zone game board (contract Section 8): game_out while
                 flying in hold mode is ignored (T3.10); Stop, mode game, Start; the board
                 sends zones and a knob; the knob sets the bottom blower (0 rpm, or
                 800 + knob x (n_max - 800) / 1000), silence and game over give 0 rpm;
                 the operator's Stop ends the run.
                 game_in is read throughout: rate, ball height, range, enabled.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import os
import platform
import random
import struct
import subprocess
import sys
import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path
from m3sim.fan_timing import FanTiming

sys.path.insert(0, str(Path(__file__).resolve().parent))
from m3sim import contract as ct  # noqa: E402
from m3sim.plant import Plant, PlantParams  # noqa: E402

HERE = Path(__file__).resolve().parent
MODULE = HERE.parents[1]  # modules/m3-control-firmware
CONFIG = MODULE / "config" / "hil_config.json"
if not CONFIG.exists():  # personal copy not made yet: the committed example
    CONFIG = MODULE / "config" / "hil_config.example.json"
STATE_NAMES = {0: "Idle", 1: "Launch", 2: "Run", 3: "Fault"}


def new_session() -> int:
    """Random session id, as every real sender picks at start. Never derived from --seed:
    two runs with the same seed must still look like two restarts to the board, or it
    ignores the second run's frames as old ones (same session, lower sequence numbers)."""
    return int.from_bytes(os.urandom(4), "little")


class SimM1:
    """Minimal blower controller: link timeout, latching, re-arm, state."""

    LINK_TIMEOUT_S = 0.100

    def __init__(self) -> None:
        self.state = ct.M1_OFF
        self.rpm_cmd = 0.0
        self.requested_rpm: int | None = None
        self.enabled = False
        self.last_cmd_t: float | None = None
        self.seq = ct.SeqTracker()
        self.last_seq = 0
        self.fault_code = 0
        self.cmds = 0
        self.board_enable = False   # enable flag of the board's last fan_cmd
        self.fault_latched = False  # a blower fault: re-arm refused until the cause is cleared
        self.estop_pressed = False

    def inject_fault(self, code: int = 1) -> None:
        self.fault_latched, self.fault_code = True, code
        self.state, self.enabled, self.rpm_cmd = ct.M1_FAULT, False, 0.0

    def press_estop(self) -> None:
        self.estop_pressed = True
        self.state, self.enabled, self.rpm_cmd = ct.M1_ESTOP, False, 0.0

    def clear(self) -> None:
        """Cause gone (fault repaired, E-stop released): still off until M3 re-arms."""
        self.fault_latched = self.estop_pressed = False
        self.fault_code = 0
        if self.state == ct.M1_ESTOP:
            self.state = ct.M1_OFF

    def on_fan_cmd(self, frame: ct.Frame, now: float) -> None:
        if self.seq.accept(frame.session, frame.seq) == "old":
            return  # repeated frames never count as valid commands
        rpm, _top, flags = ct.unpack(ct.FAN_CMD, frame.payload)
        self.requested_rpm = rpm
        self.cmds += 1
        self.board_enable = bool(flags & ct.FCMD_ENABLE)  # the board's own decision, whatever M1 does
        self.last_cmd_t, self.last_seq = now, frame.seq
        if self.estop_pressed or self.fault_latched:
            self.enabled, self.rpm_cmd = False, 0.0
            return
        if flags & ct.FCMD_REARM and self.state in (ct.M1_OFF, ct.M1_FAULT):
            self.state = ct.M1_ARMED
        self.enabled = bool(flags & ct.FCMD_ENABLE) and self.state in (ct.M1_ARMED, ct.M1_RUN)
        self.state = ct.M1_RUN if self.enabled else (ct.M1_ARMED if self.state == ct.M1_RUN else self.state)
        self.rpm_cmd = rpm if self.enabled else 0.0

    def tick(self, now: float) -> None:
        if self.last_cmd_t is not None and now - self.last_cmd_t > self.LINK_TIMEOUT_S:
            if self.state in (ct.M1_ARMED, ct.M1_RUN):
                self.state = ct.M1_OFF  # lost link: latched off until re-armed
            self.enabled, self.rpm_cmd = False, 0.0


class M2Filter:
    """M2 stand-in filter: same alpha-beta filter and numbers as tools/m2_standin.h.

    M2 sends the raw height AND a filtered one (its Kalman filter, moved forward by
    the camera delay). This one is deliberately weaker than M2's own pass conditions
    (R2.4, R2.5; checked in sim/tests/test_m2_standin.py), so M3 is never tested
    against a better M2 than the contract promises.
    """

    ALPHA, BETA, FRAME_S = 0.35, 0.06, 1 / 60

    def __init__(self) -> None:
        self.x = self.v = 0.0
        self.frame: int | None = None

    def update(self, z: float, frame: int, delay_s: float) -> float:
        if self.frame is None:
            self.x, self.v = z, 0.0
        else:
            dt = (frame - self.frame) * self.FRAME_S
            if dt <= 0 or dt > 0.2:
                dt = self.FRAME_S
            xp = self.x + self.v * dt
            r = z - xp
            self.x = xp + self.ALPHA * r
            self.v += self.BETA * r / dt
        self.frame = frame
        return self.x + self.v * delay_s


class Rig:
    """Plant + simulated M1 + simulated camera. Bytes in from the board, bytes out to it."""

    def __init__(self, params: PlantParams, noise_mm: float, drop: float, delay_s: float, seed: int | None) -> None:
        self.plant, self.m1 = Plant(params), SimM1()
        self.rng = random.Random(seed)
        self.noise_mm, self.drop, self.delay_s = noise_mm, drop, delay_s
        self.dec = ct.Decoder()
        self.m2_session = new_session()  # a restarted sender always has a new session (Section 2.3)
        self.m1_session = new_session()
        self.frame_no = self.fs_seq = 0
        self.next_frame = self.next_fs = 0.0
        self.history: deque[tuple[float, float]] = deque()
        self.camera = "ok"        # "ok", "off" (M2 silent) or "bridged" (only predicted heights)
        self.fan_state_on = True   # False: the fan_state link is cut
        self.last_meas: float | None = None
        self.last_real_rx_s = None
        self.last_real_payload = None
        self.last_fan_state_rx_s = None
        self.m2f = M2Filter()

    def step(self, now: float, dt: float, from_board_m1: bytes) -> tuple[bytes, bytes]:
        """Advances the rig to `now`. Returns (bytes for the board's USB, bytes for its Serial2)."""
        self.plant.step(self.m1.rpm_cmd, dt)
        self.history.append((now, self.plant.h_mm))
        for frame in self.dec.feed(from_board_m1):
            if frame.type == ct.FAN_CMD:
                self.m1.on_fan_cmd(frame, now)
        self.m1.tick(now)

        usb = b""
        if now >= self.next_frame:  # M2: 60 fps, delayed, noisy
            self.next_frame += 1 / 60
            seen = None
            while self.history and self.history[0][0] <= now - self.delay_s:
                seen = self.history.popleft()
            if seen is not None:
                self.history.appendleft(seen)  # keep the newest delayed sample
            if self.camera != "off" and seen is not None and self.rng.random() >= self.drop:
                h = seen[1] + self.rng.gauss(0, self.noise_mm)
                hf = self.m2f.update(h, self.frame_no, self.delay_s)
                flags = ct.HFLAG_RAW_VALID | ct.HFLAG_FILT_VALID
                if self.camera == "bridged":  # filter predicts, no real measurement behind it
                    flags = ct.HFLAG_FILT_VALID | ct.HFLAG_BRIDGED
                payload = ct.pack(ct.HEIGHT, round(h), round(hf), round(self.m2f.v), flags,
                                  self.frame_no, int(seen[0] * 1e6), 600)
                if self.camera == "repeated" and self.last_real_payload is not None:
                    payload = self.last_real_payload  # fresh transport sequence, stale camera frame
                elif self.camera == "ok":
                    self.last_real_rx_s = now
                    self.last_real_payload = payload
                self.last_meas = ct.unpack(ct.HEIGHT, payload)[1]
                usb = ct.encode_frame(ct.HEIGHT, self.m2_session, self.frame_no, payload)
            self.frame_no += 1

        m1 = b""
        if now >= self.next_fs and self.fan_state_on:  # M1: fan_state 100 Hz
            self.next_fs += 0.010
            payload = ct.pack(ct.FAN_STATE, int(self.plant.rpm), 0, 0, self.m1.state, self.m1.fault_code,
                              self.m1.last_seq)
            m1 = ct.encode_frame(ct.FAN_STATE, self.m1_session, self.fs_seq, payload)
            self.fs_seq += 1
            self.last_fan_state_rx_s = now
        return usb, m1


class VirtualBoard:
    """tools/vboard.c over a pipe, lock-step: one exchange per simulated millisecond."""

    def __init__(self, exe: Path, target_mm: float) -> None:
        exe = exe.resolve()
        if not exe.exists() and exe.with_suffix(".exe").exists():
            exe = exe.with_suffix(".exe")  # gcc on Windows adds .exe
        self.p = subprocess.Popen([str(exe), str(target_mm)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.state, self.stuck = 3, 0

    @staticmethod
    def _rec(kind: int, now_ms: int, data: bytes) -> bytes:
        return struct.pack("<BIH", kind, now_ms, len(data)) + data

    def exchange(self, now_ms: int, usb: bytes, m1: bytes, datagrams: list[bytes],
                 game: bytes = b"", game_in: bool = False) -> tuple[bytes, list[bytes]]:
        """game: bytes arriving on Serial1 (game_out); game_in: the board's game_in period is
        due (main.cpp sends it every 33 ms), the frame is left in self.game_in_bytes."""
        out = b"".join(self._rec(2, now_ms, d) for d in datagrams)
        if usb:
            out += self._rec(0, now_ms, usb)
        if m1:
            out += self._rec(1, now_ms, m1)
        if game:
            out += self._rec(4, now_ms, game)
        if game_in:
            out += self._rec(5, now_ms, b"")
        self.p.stdin.write(out + self._rec(3, now_ms, b""))
        self.p.stdin.flush()
        self.game_in_bytes = b""
        if game_in:  # answered at once, before the end-of-millisecond reply
            (n,) = struct.unpack("<H", self._read(2))
            self.game_in_bytes = self._read(n)
        (n,) = struct.unpack("<H", self._read(2))
        serial_out = self._read(n)
        self.state, self.stuck = self._read(2)
        (n,) = struct.unpack("<H", self._read(2))
        udp_out = [d for d in self._read(n).split(b"\n") if d]
        return serial_out, udp_out

    def _read(self, n: int) -> bytes:
        buf = b""
        while len(buf) < n:
            chunk = self.p.stdout.read(n - len(buf))
            if not chunk:
                raise RuntimeError(f"virtual board exited (code {self.p.poll()})")
            buf += chunk
        return buf

    def close(self) -> None:
        self.p.stdin.close()
        rc = self.p.wait(timeout=5)
        if rc:
            raise RuntimeError(f"virtual board exited (code {rc})")


class UdpLink:
    """Real board: commands and target_points to board_ip:5005; acks and status come back here.

    board_ip "auto" (or empty): the board's address is taken from its first status
    datagram; anything to send before that waits.
    """

    def __init__(self, board_ip: str, board_port: int, local_port: int) -> None:
        import socket

        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("0.0.0.0", local_port))
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
        self.sock.setblocking(False)
        self.send_dropped = 0  # datagrams dropped because the send buffer was full (slow Wi-Fi)
        if hasattr(socket, "SIO_UDP_CONNRESET"):  # Windows: no error from an ICMP 'port unreachable'
            self.sock.ioctl(socket.SIO_UDP_CONNRESET, False)
        self.board_port = board_port
        self.board_ip = None if board_ip in (None, "", "auto") else board_ip
        self.pending: list[bytes] = []

    def exchange(self, datagrams: list[bytes]) -> list[bytes]:
        self.pending += datagrams
        if self.board_ip:
            for d in self.pending:
                try:
                    self.sock.sendto(d, (self.board_ip, self.board_port))
                except BlockingIOError:  # Wi-Fi slower than our offered load: UDP drops it
                    self.send_dropped += 1
            self.pending = []
        else:
            self.pending = self.pending[-64:]  # keep the newest until the board is found
        got = []
        while True:
            try:
                data, (ip, _port) = self.sock.recvfrom(2048)
            except ConnectionResetError:
                continue
            except (BlockingIOError, OSError):
                return got
            if self.board_ip is None and b'"type":"status"' in data:
                self.board_ip = ip
                print(f"board found at {ip}", file=sys.stderr)
            got.append(data)


def restart_board(h_port, udp: "UdpLink", timeout_s: float = 20.0) -> None:
    """Restarts the real board through its EN pin (RTS of the USB serial) and waits until it
    is back on Wi-Fi with a new session, so every run starts from power-up (Fault), as the
    board does on the rig. A real board keeps its mode, gains and targets between runs."""
    def first_status(limit_s: float) -> dict | None:
        end = time.perf_counter() + limit_s
        while time.perf_counter() < end:
            for d in udp.exchange([]):
                try:
                    m = json.loads(d)
                except ValueError:
                    continue
                if m.get("type") == "status":
                    return m
            time.sleep(0.01)
        return None

    before = first_status(3.0)
    h_port.rts = True   # EN low: reset
    time.sleep(0.15)
    h_port.rts = False  # EN high, GPIO0 high (DTR off): normal boot
    end = time.perf_counter() + timeout_s
    while time.perf_counter() < end:
        m = first_status(end - time.perf_counter())
        if m and (before is None or m.get("session") != before.get("session")):
            h_port.reset_input_buffer()  # boot messages of this intended restart
            return
    raise RuntimeError("the board did not come back after the restart (Wi-Fi?)")


def open_serial(port: str):
    """Opens a serial port WITHOUT toggling DTR/RTS: on an ESP32 dev board those lines
    drive EN and GPIO0, and opening the port would reset the board (or hold it in the
    bootloader)."""
    import serial  # pyserial, only needed with a real board

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0
    s.dtr = False
    s.rts = False
    s.open()
    return s


class NetLoad:
    """Extra Wi-Fi traffic for R3.3: valid JSON the board receives, parses and ignores."""

    def __init__(self, rate_hz: float, size: int = 900) -> None:
        self.period = 1.0 / rate_hz if rate_hz > 0 else None
        self.next = 0.0
        self.payload = "x" * max(0, size - 80)
        self.sent = 0

    def step(self, now: float) -> list[bytes]:
        if self.period is None or now < self.next:
            return []
        self.next = now + self.period
        self.sent += 1
        return [json.dumps({"type": "load", "src": "hil", "session": 1, "t": int(now * 1000),
                            "pad": self.payload}).encode()]


class Operator:
    """Stands in for M5: Reset, then Start (retried until accepted); reads acks and status."""

    RETRY_S = 0.3

    def __init__(self, rng: random.Random) -> None:
        self.session = new_session()
        self.next_id = 1
        self.sent: dict[int, str] = {}
        self.acks: list[dict] = []
        self.status: dict | None = None
        self.n_status = 0
        self.bad_json = 0
        self.started_at: float | None = None
        self.starts: list[float] = []      # every accepted Start (the first, then after each recovery)
        self._next_try = 0.05
        self._reset_ok = False
        self._extra: list[tuple[float, dict]] = []
        self.status_log: list[tuple[float, dict]] = []  # (receive time, status)

    def command(self, now: float, cmd: str, **fields) -> bytes:
        rid = self.next_id
        self.next_id += 1
        self.sent[rid] = cmd
        msg = {"type": "command", "src": "m5", "session": self.session, "t": int(now * 1000),
               "request_id": rid, "cmd": cmd, **fields}
        return json.dumps(msg).encode()

    def schedule(self, at: float, cmd: str, **fields) -> None:
        self._extra.append((at, {"cmd": cmd, **fields}))

    def step(self, now: float) -> list[bytes]:
        out = []
        if self.started_at is None and now >= self._next_try:
            self._next_try = now + self.RETRY_S
            out.append(self.command(now, "start" if self._reset_ok else "reset"))
        due = [e for e in self._extra if e[0] <= now]
        for e in due:
            self._extra.remove(e)
            out.append(self.command(now, **e[1]))
        return out

    def receive(self, now: float, datagrams: list[bytes]) -> None:
        for d in datagrams:
            try:
                m = json.loads(d)
            except ValueError:
                self.bad_json += 1
                continue
            if m.get("type") == "status":
                self.status = m
                self.status_log.append((now, m))
                self.n_status += 1
            elif m.get("type") == "ack":
                m["rx_s"] = round(now, 3)
                self.acks.append(m)
                cmd = self.sent.get(m.get("request_id"))
                if cmd == "reset" and (m.get("ok") or m.get("reason") == "wrong_state"):
                    self._reset_ok = True  # wrong_state: already Idle (after a Stop), Start is next
                if cmd == "start" and m.get("ok") and self.started_at is None:
                    self.started_at = now
                    self.starts.append(now)

    def restart(self, now: float) -> None:
        """Recover after a fault the normal way: Reset (retried while refused), then Start."""
        self.started_at, self._reset_ok, self._next_try = None, False, now

    def wait_for_manual_start(self) -> None:
        self._next_try = math.inf


class TargetSender:
    """Stands in for M4: target_points at 30 Hz, 200 ms ahead, its own clock, random network delay."""

    def __init__(self, rng: random.Random, start_s: float, center: float, amp: float, freq: float,
                 max_delay_s: float) -> None:
        self.rng = rng
        self.session = new_session()
        self.clock_offset_ms = 1_000_000 + rng.randrange(100_000)  # sender clock != board clock
        self.start_s, self.center, self.amp, self.freq = start_s, center, amp, freq
        self.max_delay_s = max_delay_s
        self.next_send = start_s
        self.in_flight: list[tuple[float, bytes]] = []
        self.sent = 0

    def target(self, t_s: float) -> float:
        if t_s < self.start_s:
            return self.center
        return self.center + self.amp * math.sin(2 * math.pi * self.freq * (t_s - self.start_s))

    def step(self, now: float) -> list[bytes]:
        if now >= self.next_send:
            self.next_send += 1 / 30
            pts = []
            for k in range(7):  # now .. now + 200 ms
                ts = now + k * 0.0333
                pts.append({"t": int(ts * 1000) + self.clock_offset_ms, "h": round(self.target(ts), 1),
                            "ff": 0, "top": 0})
            msg = {"type": "target_points", "src": "m4", "session": self.session,
                   "t": int(now * 1000) + self.clock_offset_ms, "points": pts}
            self.in_flight.append((now + self.rng.uniform(0, self.max_delay_s), json.dumps(msg).encode()))
            self.sent += 1
        due = [p for p in self.in_flight if p[0] <= now]
        for p in due:
            self.in_flight.remove(p)
        return [p[1] for p in sorted(due)]


class HoldTargets(TargetSender):
    """Stands in for M4 holding a level: target_points for a constant height that the
    operator (panel slider, Up/Down keys) or a scenario (step) can change. M3 sees exactly
    what M4 would send; the level change is a step, which M3 turns into a ramp."""

    def __init__(self, rng: random.Random, level_mm: float, max_delay_s: float = 0.0) -> None:
        super().__init__(rng, 0.0, level_mm, 0.0, 0.0, max_delay_s)
        self.changes: list[tuple[float, float]] = [(-1e9, level_mm)]  # (time from, level)

    def set_level(self, at_s: float, level_mm: float) -> None:
        self.changes.append((at_s, level_mm))
        self.changes.sort()

    @property
    def level(self) -> float:
        return self.changes[-1][1]

    def target(self, t_s: float) -> float:
        lv = self.changes[0][1]
        for at, v in self.changes:
            if at <= t_s:
                lv = v
        return lv


GAME_PLAYING, GAME_OVER = 2, 4  # game_out.phase (contract: 0 waiting, 1 countdown, 2 playing, 3 paused, 4 over)


class GameBoard:
    """Stands in for M5's zone game board on the control board's Serial1 (contract Section 8).
    Sends game_out at 30 Hz with its own session, seq + 1 per frame: zone and knob from plan
    [(from_s, zone, knob_pm)], in_zone on, phase playing and a rising score; from over_at on
    phase over with the knob at 0. Silent during silent = (from_s, to_s), as a game board that
    stopped. Reads every game_in the board sends."""

    PERIOD = 1 / 30

    def __init__(self, plan: list[tuple[float, int, int]], over_at: float | None,
                 silent: tuple[float, float] | None = None) -> None:
        self.session = new_session()
        self.seq = 0
        self.plan = sorted(plan)
        self.over_at, self.silent = over_at, silent
        self.next = 0.0
        self.sent = 0
        self.dec = ct.Decoder()
        self.rx: list[tuple[float, int, tuple, float]] = []  # (rx time, seq, game_in fields, true h)

    def zone_knob(self, t_s: float) -> tuple[int, int]:
        zk = self.plan[0][1:]
        for at, zone, knob in self.plan:
            if at <= t_s:
                zk = (zone, knob)
        return zk

    def game_in_due(self, now: float) -> bool:  # virtual board: main.cpp's 33 ms game_in period
        due = not hasattr(self, "_next_in") or now >= self._next_in
        if due:
            self._next_in = now + 0.0333
        return due

    def step(self, now: float) -> bytes:
        if now < self.next:
            return b""
        self.next = self.next + self.PERIOD if self.next + self.PERIOD > now else now + self.PERIOD
        if self.silent and self.silent[0] <= now < self.silent[1]:
            return b""
        over = self.over_at is not None and now >= self.over_at
        zone, knob = self.zone_knob(now)
        score = min(65535, int((self.over_at if over else now) * 10))
        payload = ct.pack(ct.GAME_OUT, zone, 1, GAME_OVER if over else GAME_PLAYING, score, 0 if over else knob)
        frame = ct.encode_frame(ct.GAME_OUT, self.session, self.seq, payload)
        self.seq += 1
        self.sent += 1
        return frame

    def feed(self, data: bytes, now: float, true_h: float) -> None:
        for f in self.dec.feed(data):
            if f.type == ct.GAME_IN:
                self.rx.append((now, f.seq, ct.unpack(ct.GAME_IN, f.payload), true_h))


# The game scenario's script (s). Phase 1, hold mode: the game board already sends zone 5 at
# full knob, which M3 must ignore (T3.10). Phase 2, game mode: zones and knob values, silence,
# game over; the knob sets the bottom blower. The operator's Stop ends the run.
GAME_PLAN = [(0.0, 5, 1000), (7.0, 2, 400), (18.0, 4, 700), (28.0, 1, 200)]
GAME_STOP_AT, GAME_MODE_AT, GAME_START_AT = 6.0, 8.0, 8.3
GAME_SILENT = (25.0, 28.0)
GAME_OVER_AT = 35.0
GAME_END_STOP_AT = 36.5
GAME_DURATION = 38.0
GAME_HOLD_WINDOWS = [(16.0, 18.0), (26.0, 28.0), (33.0, 35.0)]  # blower steady
GAME_N_MAX = 5800.0  # n_max_rpm default; the scenario does not change it


def game_knob_rpm(knob_pm: int) -> int:
    """Contract Section 8: 0 for 0, otherwise 800 + knob x (n_max - 800) / 1000."""
    return 0 if knob_pm == 0 else round(800 + knob_pm * (GAME_N_MAX - 800) / 1000)


def game_summary(gb: GameBoard, status_log: list[tuple[float, dict]], hold_target_mm: float,
                 cmds: list[tuple[float, int, int]]) -> dict:
    """Measurements of the game scenario (all times on this computer's clock)."""
    g: dict = {"game_out_sent": gb.sent, "game_in_count": len(gb.rx)}
    rx = [r for r in gb.rx if 1.0 <= r[0] < GAME_END_STOP_AT]
    if len(rx) >= 2:
        g["game_in_rate_hz"] = round((len(rx) - 1) / (rx[-1][0] - rx[0][0]), 2)
        g["game_in_max_gap_ms"] = round(max(b[0] - a[0] for a, b in zip(rx, rx[1:])) * 1000.0, 1)
        g["game_in_seq_gaps"] = sum(1 for a, b in zip(gb.rx, gb.rx[1:]) if b[1] != a[1] + 1)
    if gb.rx:
        lo, hi = gb.rx[-1][2][1], gb.rx[-1][2][2]
        g["range_mm"] = [lo, hi]
    else:
        lo, hi = 100, 850
    # ball height in game_in against the true height, while the ball holds a level
    ball_err = [abs(f[0] - h) for t, _s, f, h in gb.rx
                if f[0] != -32768 and any(a <= t < b for a, b in GAME_HOLD_WINDOWS)]
    if ball_err:
        g["ball_err_mean_mm"] = round(sum(ball_err) / len(ball_err), 2)
        g["ball_err_max_mm"] = round(max(ball_err), 2)
    st = [(t, s) for t, s in status_log]

    def states(a: float, b: float) -> list[dict]:
        return [s for t, s in st if a <= t < b]

    in_game = [f for t, _s, f, _h in gb.rx if GAME_START_AT + 3.0 <= t < GAME_END_STOP_AT]
    g["enabled_while_flying"] = bool(in_game) and all(f[3] == 1 for f in in_game)
    g["enabled_in_hold_mode"] = any(f[3] for t, _s, f, _h in gb.rx if 2.0 <= t < GAME_STOP_AT)
    g["enabled_after_stop"] = any(f[3] for t, _s, f, _h in gb.rx if t >= GAME_END_STOP_AT + 0.5)
    # phase 1: game_out while flying in hold mode changes nothing
    ph1 = [s for s in states(3.0, GAME_STOP_AT) if s.get("state") == "run"]
    g["ignored_target_dev_mm"] = (round(max(abs(s.get("target_mm", 0) - hold_target_mm) for s in ph1), 2)
                                  if ph1 else None)
    g["ignored_mode_hold"] = bool(ph1) and all(s.get("mode") == "hold" for s in ph1)
    # phase 2: the knob sets the bottom blower (fan_cmd seen on the M1 line)
    ph2 = states(GAME_START_AT + 3.0, GAME_END_STOP_AT)
    g["game_all_run"] = bool(ph2) and all(s.get("state") == "run" and s.get("mode") == "game" for s in ph2)
    g["knob"] = []
    for a, b in GAME_HOLD_WINDOWS + [(GAME_OVER_AT + 0.5, GAME_END_STOP_AT)]:
        silent_w = gb.silent is not None and gb.silent[0] <= a and b <= gb.silent[1] + 0.2
        over_w = a >= GAME_OVER_AT
        knob = 0 if silent_w or over_w else gb.zone_knob(a)[1]
        seen = [(r, f) for t, r, f in cmds if a <= t < b]
        g["knob"].append({
            "from_s": a, "knob_pm": knob, "want_rpm": game_knob_rpm(knob),
            "rpm": sorted({r for r, _f in seen}) if seen else None,
            "ok": bool(seen) and all(abs(r - game_knob_rpm(knob)) <= 1 and f & ct.FCMD_ENABLE for r, f in seen),
        })
    g["low_rpm_cmds"] = sum(1 for t, r, f in cmds if f & ct.FCMD_ENABLE and 0 < r < 800)
    silent = states(*GAME_SILENT)
    g["held_while_silent"] = bool(silent) and all(s.get("state") == "run" for s in silent)
    late = states(GAME_OVER_AT - 2.0, GAME_OVER_AT)
    g["status_phase_score"] = [late[-1].get("game_phase"), late[-1].get("game_score")] if late else None
    over = states(GAME_OVER_AT + 0.5, GAME_END_STOP_AT)
    g["over_phase_still_run"] = bool(over) and all(s.get("game_phase") == GAME_OVER and s.get("state") == "run"
                                                   for s in over)
    after = states(GAME_END_STOP_AT + 0.5, 1e9)
    g["idle_after_stop"] = bool(after) and all(s.get("state") == "idle" and s.get("fault") == "none" for s in after)
    return g


def game_checks(g: dict) -> list[tuple[str, bool]]:
    """Pass/fail of the game scenario; the same limits for the virtual and the real board."""
    def num(k, d=g):
        v = d.get(k)
        return v if type(v) in (int, float) and math.isfinite(v) else None

    rate, gap = num("game_in_rate_hz"), num("game_in_max_gap_ms")
    out = [
        (f"game_in at 30 Hz: {rate} Hz, max gap {gap} ms, seq gaps {g.get('game_in_seq_gaps')}",
         rate is not None and 27.0 <= rate <= 33.0 and gap is not None and gap <= 60.0
         and g.get("game_in_seq_gaps") == 0),
        (f"game_in range {g.get('range_mm')}", g.get("range_mm") == [100, 850]),
        (f"game_in ball height vs true: mean {g.get('ball_err_mean_mm')} mm, max {g.get('ball_err_max_mm')} mm",
         num("ball_err_mean_mm") is not None and num("ball_err_mean_mm") <= 15.0 and num("ball_err_max_mm") <= 50.0),
        ("game_in enabled only while flying in game mode",
         g.get("enabled_while_flying") is True and g.get("enabled_in_hold_mode") is False
         and g.get("enabled_after_stop") is False),
        (f"T3.10 game_out in hold mode ignored: target moved {g.get('ignored_target_dev_mm')} mm",
         num("ignored_target_dev_mm") is not None and num("ignored_target_dev_mm") <= 1.0 and g.get("ignored_mode_hold")),
    ]
    out += [
        ("game mode: Run from Start to Stop", g.get("game_all_run") is True),
    ]
    for k in g.get("knob", []):
        out.append((f"knob {k['knob_pm']} at {k['from_s']} s: fan_cmd {k['rpm']} rpm, want {k['want_rpm']}",
                    k["ok"] is True))
    out += [
        (f"never 1-799 rpm while enabled: {g.get('low_rpm_cmds')}", g.get("low_rpm_cmds") == 0),
        ("game board silent: 0 rpm, still Run", g.get("held_while_silent") is True),
        (f"status echoes phase and score: {g.get('status_phase_score')}",
         bool(g.get("status_phase_score")) and g["status_phase_score"][0] == GAME_PLAYING
         and (g["status_phase_score"][1] or 0) > 0),
        ("game over is reported, not a Stop", g.get("over_phase_still_run") is True),
        ("operator Stop ends the game: Idle", g.get("idle_after_stop") is True),
    ]
    return out


@dataclass
class Result:
    scenario: str
    mode: str
    system: str
    duration_s: float
    target_mm: float
    inputs: dict = field(default_factory=dict)
    simulated_elapsed_s: float | None = None
    execution_seconds: float | None = None
    mean_err_mm: float | None = None
    p2p_mm: float | None = None
    final_state: str = ""
    m1_state: int = 0
    fan_cmds: int = 0
    fan_timing: dict | None = None
    fan_timing_log: str = ""
    crc_errors: int = 0
    started_at_s: float | None = None
    acks: list[dict] = field(default_factory=list)
    status_msgs: int = 0
    bad_json: int = 0
    last_status: dict | None = None
    # targets (T3.7)
    targets_sent: int = 0
    net_load_sent: int = 0
    udp_send_dropped: int = 0         # real board: our datagrams dropped, send buffer full
    net_delay_ms: dict | None = None  # real board: one-way Wi-Fi delay of status above the fastest one
    board_diag: dict | None = None
    board_restarts: int = 0           # real board: restarts seen on its USB serial    # status.diag at the end: R3.3 latency counters (real board)
    target_err_mean_mm: float | None = None  # board's target vs sent trajectory
    target_err_max_mm: float | None = None
    # step (T3.8)
    overshoot_mm: float | None = None
    settle_s: float | None = None
    # failures (T3.5, T3.6, T3.11) and the reset sequence (T3.2)
    fault_injected_s: float | None = None
    output_disabled_s: float | None = None
    off_after_loss_ms: float | None = None   # fault injected -> blower commanded off
    fault_after_ms: float | None = None      # fault injected -> board in Fault
    fault_cause: str | None = None           # from status
    in_fault_until_reset: bool | None = None # still Fault when the operator sent Reset
    restarted_at_s: float | None = None      # Start accepted again after the recovery
    log: str = ""
    last_real_to_disable_ms: float | None = None
    last_fan_state_to_disable_ms: float | None = None
    last_real_to_fault_ms: float | None = None
    last_fan_state_to_fault_ms: float | None = None
    session_restarted: bool = False
    pre_fault_running: bool | None = None
    disabled_command_zero: bool | None = None
    unexpected_reenable: bool | None = None
    game: dict | None = None                 # scenario game: see game_summary()
    notes: list[str] = field(default_factory=list)


FAULT_SCENARIOS = ("camera_loss", "bridged_only", "m1_fault", "estop", "fan_state_lost", "repeated_frame", "m2_restart")
SCENARIOS = ("hold", "step", "targets", "commands", "manual", "game") + FAULT_SCENARIOS
SETTLED_BAND_MM = 20.0


def run(args: argparse.Namespace, on_sample=None, control=None, *,
        operator_factory=None, hold_targets_factory=None, virtual_board_factory=None) -> Result:
    """Runs one scenario. on_sample(dict) is called every 10 ms (live plot).

    control: a queue.Queue of operator actions for the manual scenario (control panel):
    ("target", mm) = M4 hold level, ("reset",), ("start",), ("stop",), ("go",) = Reset then
    Start, ("fault", name, on) with name camera_off / bridged / fan_state_off / m1_fault /
    estop, ("quit",)."""
    started = time.perf_counter()
    config_path = Path(args.config)
    if args.virtual and not config_path.exists() and config_path == CONFIG:
        config_path = MODULE / "config" / "hil_config.example.json"
    cfg = json.loads(config_path.read_text(encoding="utf-8"))
    params = PlantParams.load(cfg.get("plant_params")).scaled(args.model_scale)
    rig = Rig(params, args.noise_mm, args.drop, cfg.get("camera_delay_s", 0.030), args.seed)
    timing = FanTiming()
    mode = "virtual" if args.virtual else "serial"
    sc = args.scenario
    # step: launch to --target (500 mm, the cleanest launch), move to --step-from at --move-at,
    # then the measured step --step-from -> --step-to at --settle.
    hold_mm = args.target
    res = Result(sc, mode, platform.system(), args.duration, args.step_to if sc == "step" else args.target)
    op = (operator_factory or Operator)(rig.rng)
    if sc == "manual" and args.manual_start:
        op.wait_for_manual_start()
    m4 = None
    if sc == "targets":
        m4 = TargetSender(rig.rng, max(0.0, args.settle - 5.0), args.target, args.amp, args.freq, args.max_delay)
    elif sc in ("step", "manual"):
        m4 = (hold_targets_factory or HoldTargets)(rig.rng, args.target)
    if sc == "manual" and args.duration == 30.0:
        args.duration = 3600.0  # until the window is closed
    gb = None
    game_start_due = False
    if sc == "game":
        gb = GameBoard(GAME_PLAN, GAME_OVER_AT, GAME_SILENT)
        args.duration = max(args.duration, GAME_DURATION)
        op.schedule(GAME_STOP_AT, "stop")
        op.schedule(GAME_MODE_AT, "mode", mode="game")  # mode changes only while not flying
        op.schedule(GAME_END_STOP_AT, "stop")
        game_start_due = True
    game_cmds: list[tuple[float, int, int]] = []
    input_keys = ["target", "duration", "noise_mm", "drop", "model_scale", "seed"]
    if sc in ("hold", "step", "targets", "commands"):
        input_keys.append("settle")
    if sc == "step":
        input_keys.extend(("step_from", "step_to", "move_at"))
    if sc == "targets":
        input_keys.extend(("amp", "freq", "max_delay"))
    if sc in FAULT_SCENARIOS:
        input_keys.append("fault_at")
    if args.net_load:
        input_keys.append("net_load")
    res.inputs = {key.replace("_", "-"): getattr(args, key) for key in input_keys}
    if sc == "commands":
        op.schedule(args.settle, "set", param="kp", value=1.2)
        op.schedule(args.settle + 0.5, "set", param="abs_max_rpm", value=7000)   # safety limit: refused
        op.schedule(args.settle + 1.0, "set", param="kp", value=999)             # out of range: refused
        op.schedule(args.settle + 1.5, "mode", mode="game")                      # flying: refused
    step_at = args.settle if sc == "step" else None
    if step_at is not None:  # M4 moves the hold level: down to --step-from, then the measured step
        m4.set_level(args.move_at, args.step_from)
        m4.set_level(step_at, args.step_to)
    load = NetLoad(args.net_load)
    fault_at = args.fault_at if sc in FAULT_SCENARIOS else None
    clear_at = fault_at + 1.0 if fault_at is not None else None
    restart_at = fault_at + 2.0 if fault_at is not None else None

    out_dir = args.output_dir or MODULE / "reports" / "generated"
    out_dir.mkdir(parents=True, exist_ok=True)
    log_path = out_dir / (time.strftime(f"hil_{sc}_{mode}_%Y-%m-%d_%H-%M-%S") + f"_{time.time_ns()}.csv")
    res.log = str(log_path)

    board = udp = h_port = m1_port = game_port = None
    if args.virtual:
        board = (virtual_board_factory or VirtualBoard)(Path(args.virtual), hold_mm)
    else:
        h_port = open_serial(cfg["height_port"])
        m1_port = open_serial(cfg["m1_port"])
        if gb:
            if not cfg.get("game_port"):
                raise SystemExit("scenario game needs game_port in config/hil_config.json "
                                 "(USB-UART adapter on GPIO26/27)")
            game_port = open_serial(cfg["game_port"])
        udp = UdpLink(cfg.get("board_ip", "auto"), cfg.get("board_udp_port", 5005), cfg.get("hil_udp_port", 5010))
        if not args.no_restart:
            restart_board(h_port, udp)
            m1_port.reset_input_buffer()  # bytes on the M1 line while the board was in reset
            if game_port:
                game_port.reset_input_buffer()

    def board_state() -> str:
        if board:
            return STATE_NAMES.get(board.state, str(board.state))
        return op.status.get("state", "").capitalize() if op.status else ""

    errs: list[float] = []
    usb_text = b""
    lo, hi = float("inf"), float("-inf")
    step_direction = 1 if args.step_to >= args.step_from else -1
    overshoot = None
    settled_since = None
    off_at = fault_seen_at = None
    fault_latched = True
    last_real_before_fault = last_fs_before_fault = None
    output_decoder = ct.Decoder()
    from_board = b""
    t0 = time.perf_counter()
    now = last = 0.0
    step_ms = 0
    last_sample = -1.0
    with log_path.open("w", newline="", encoding="utf-8") as fh:
        log = csv.writer(fh)
        log.writerow(["t_s", "true_h_mm", "meas_mm", "board_target_mm", "ref_mm", "rpm", "rpm_cmd",
                      "m1_state", "board_state", "requested_rpm"])
        while now < args.duration:
            if board:
                step_ms += 1
                now = step_ms / 1000.0
                if args.realtime:
                    lag = now - (time.perf_counter() - t0)
                    if lag > 0.002:
                        time.sleep(lag)
            else:
                now = time.perf_counter() - t0
            dt, last = now - last, now

            if fault_at is not None and now >= fault_at and (clear_at is None or now < clear_at):
                if sc in ("camera_loss", "m2_restart"):
                    rig.camera = "off"
                elif sc == "repeated_frame":
                    rig.camera = "repeated"
                elif sc == "bridged_only":
                    rig.camera = "bridged"
                elif sc == "fan_state_lost":
                    rig.fan_state_on = False
                elif sc == "m1_fault" and rig.m1.state != ct.M1_FAULT:
                    rig.m1.inject_fault(code=7)
                elif sc == "estop" and not rig.m1.estop_pressed:
                    rig.m1.press_estop()
            if clear_at is not None and now >= clear_at and (rig.camera != "ok" or not rig.fan_state_on
                                                             or rig.m1.fault_latched or rig.m1.estop_pressed):
                if sc == "m2_restart" and not res.session_restarted:
                    old_session = rig.m2_session
                    rig.m2_session = new_session()
                    while rig.m2_session == old_session:
                        rig.m2_session = new_session()
                    rig.frame_no = 0
                    rig.m2f = M2Filter()
                    res.session_restarted = True
                rig.camera, rig.fan_state_on = "ok", True
                rig.next_fs = now
                rig.m1.clear()
            if restart_at is not None and now >= restart_at and res.in_fault_until_reset is None:
                res.in_fault_until_reset = fault_latched and fault_seen_at is not None and board_state() == "Fault"
                op.restart(now)

            if fault_at is not None and now >= fault_at and res.pre_fault_running is None:
                res.fault_injected_s = now
                res.pre_fault_running = board_state() == "Run"
                last_real_before_fault = rig.last_real_rx_s
                last_fs_before_fault = rig.last_fan_state_rx_s
            usb, m1 = rig.step(now, dt, from_board)
            while control is not None and not control.empty():  # live plot keys (manual scenario)
                act = control.get_nowait()
                if act[0] == "target":
                    m4.set_level(now, act[1])
                elif act[0] == "set":
                    op.schedule(now, "set", param=act[1], value=act[2])
                elif act[0] in ("stop", "reset", "start"):
                    op.schedule(now, act[0])
                elif act[0] == "go":
                    op.restart(now)
                elif act[0] == "fault":
                    name, on = act[1], act[2]
                    if name == "camera_off":
                        rig.camera = "off" if on else "ok"
                    elif name == "bridged":
                        rig.camera = "bridged" if on else "ok"
                    elif name == "fan_state_off":
                        rig.fan_state_on = not on
                        rig.next_fs = now
                    elif name == "m1_fault":
                        rig.m1.inject_fault(code=7) if on else rig.m1.clear()
                    elif name == "estop":
                        rig.m1.press_estop() if on else rig.m1.clear()
                elif act[0] == "quit":
                    args.duration = now
            if game_start_due and now >= GAME_START_AT:  # after Stop and mode game: Reset, Start
                game_start_due = False
                op.restart(now)
            datagrams = op.step(now) + (m4.step(now) if m4 else []) + load.step(now)
            game_out = gb.step(now) if gb else b""
            if board:
                from_board, replies = board.exchange(step_ms, usb, m1, datagrams, game_out,
                                                     gb.game_in_due(now) if gb else False)
                timing.observe(from_board, now)
                if gb:
                    gb.feed(board.game_in_bytes, now, rig.plant.h_mm)
            else:
                if usb:
                    h_port.write(usb)
                if m1:
                    m1_port.write(m1)
                if game_port:
                    if game_out:
                        game_port.write(game_out)
                    gb.feed(game_port.read(4096), now, rig.plant.h_mm)
                from_board = m1_port.read(4096)
                timing.observe(
                    from_board,
                    time.perf_counter() - t0
                )
                usb_text += h_port.read(4096)  # the board's USB serial: boot messages, crash reports
                replies = udp.exchange(datagrams)
                time.sleep(0.0005)
            op.receive(now, replies)
            for frame in output_decoder.feed(from_board):
                if gb and frame.type == ct.FAN_CMD:
                    rpm_g, _top_g, flags_g = ct.unpack(ct.FAN_CMD, frame.payload)
                    game_cmds.append((now, rpm_g, flags_g))
                if frame.type != ct.FAN_CMD or res.pre_fault_running is not True or now >= restart_at:
                    continue
                rpm, top, flags = ct.unpack(ct.FAN_CMD, frame.payload)
                if off_at is None and not (flags & ct.FCMD_ENABLE):
                    off_at = now
                    res.output_disabled_s = now
                    res.disabled_command_zero = rpm == 0 and top == 0
                    res.unexpected_reenable = False
                elif off_at is not None:
                    if flags & ct.FCMD_ENABLE:
                        res.unexpected_reenable = True
                    elif rpm != 0 or top != 0:
                        res.disabled_command_zero = False

            ref = m4.target(now) if m4 else args.target
            h = rig.plant.h_mm

            if fault_at is not None and now >= fault_at:
                state = board_state()
                if fault_seen_at is not None and now < restart_at and state != "Fault":
                    fault_latched = False
                if res.pre_fault_running is True and fault_seen_at is None and now < restart_at and state == "Fault":
                    fault_seen_at = now
                if fault_seen_at is not None and res.fault_cause is None and op.status and op.status.get("state") == "fault" and \
                        op.status_log and op.status_log[-1][0] >= fault_at:
                    res.fault_cause = op.status.get("fault")
            elif step_at is not None and now >= step_at:
                overshoot = max(overshoot or 0.0, step_direction * (h - args.step_to))
                if abs(h - ref) > SETTLED_BAND_MM:
                    settled_since = None
                elif settled_since is None:
                    settled_since = now
                if now >= step_at + 4.0:
                    errs.append(abs(h - ref))
                    lo, hi = min(lo, h), max(hi, h)
            elif step_at is None and fault_at is None and sc not in ("manual", "game") and now >= args.settle:
                errs.append(abs(h - ref))
                lo, hi = min(lo, h), max(hi, h)

            # one sample (CSV row, live plot) every 10 ms; with a real board the loop runs at
            # ~1 kHz of wall-clock time, so it is paced by time, not by loop count
            if (board and step_ms % 10 == 0) or (not board and now - last_sample >= 0.010):
                last_sample = now
                bt = op.status.get("target_mm") if op.status else None
                sample = {"t": now, "h": h, "meas": rig.last_meas, "board_target": bt, "ref": ref,
                          "rpm": rig.plant.rpm, "rpm_cmd": rig.m1.rpm_cmd, "m1_state": rig.m1.state,
                          "state": board_state(), "status": op.status,
                          "last_ack": op.acks[-1] if op.acks else None}
                log.writerow([f"{now:.3f}", f"{h:.1f}", "" if rig.last_meas is None else f"{rig.last_meas:.1f}",
                              "" if bt is None else bt, f"{ref:.1f}", f"{rig.plant.rpm:.0f}",
                              f"{rig.m1.rpm_cmd:.0f}", rig.m1.state, sample["state"],
                              "" if rig.m1.requested_rpm is None else rig.m1.requested_rpm])
                if on_sample:
                    on_sample(sample)

    res.final_state = board_state()
    res.simulated_elapsed_s = now
    if usb_text:
        # The firmware writes nothing on its USB serial; anything there is from the ESP32 ROM
        # or a crash: "rst:" = it restarted, "Guru Meditation" / "Backtrace" = a crash report.
        usb_log = log_path.with_name(log_path.stem + "_board_usb.log")
        usb_log.write_bytes(usb_text)
        text = usb_text.decode("latin-1")
        res.board_restarts = text.count("rst:")
        if res.board_restarts or "Guru Meditation" in text or "Backtrace" in text:
            res.notes.append(f"BOARD RESTARTED {res.board_restarts}x during the run; its USB output: {usb_log}")
            print(f"WARNING: the board restarted, see {usb_log}", file=sys.stderr)
    if board:
        board.close()
    if errs:
        res.mean_err_mm = sum(errs) / len(errs)
        res.p2p_mm = hi - lo
    if overshoot is not None:
        res.overshoot_mm = overshoot
        if settled_since is not None and res.final_state == "Run":
            res.settle_s = settled_since - step_at
    if fault_at is not None:
        if off_at is not None:
            elapsed_ms = (off_at - fault_at) * 1000.0
            res.off_after_loss_ms = round(elapsed_ms, 1) if board else elapsed_ms
            if last_real_before_fault is not None:
                res.last_real_to_disable_ms = round((off_at - last_real_before_fault) * 1000.0, 3)
            if last_fs_before_fault is not None:
                res.last_fan_state_to_disable_ms = round((off_at - last_fs_before_fault) * 1000.0, 3)
        if fault_seen_at is not None:
            res.fault_after_ms = round((fault_seen_at - fault_at) * 1000.0, 1)
            if last_real_before_fault is not None:
                res.last_real_to_fault_ms = round((fault_seen_at - last_real_before_fault) * 1000.0, 3)
            if last_fs_before_fault is not None:
                res.last_fan_state_to_fault_ms = round((fault_seen_at - last_fs_before_fault) * 1000.0, 3)
        if len(op.starts) >= 2:
            res.restarted_at_s = round(op.starts[1], 3)
    res.m1_state, res.fan_cmds, res.crc_errors = rig.m1.state, rig.m1.cmds, rig.dec.crc_errors
    res.started_at_s = op.started_at if not op.starts else op.starts[0]
    res.acks = [{k: a.get(k) for k in ("request_id", "cmd", "param", "ok", "pending", "applied", "reason", "rx_s")
                 if k in a} for a in op.acks]
    res.status_msgs, res.bad_json, res.last_status = op.n_status, op.bad_json, op.status
    res.targets_sent = m4.sent if m4 else 0
    res.net_load_sent = load.sent
    if udp:
        res.udp_send_dropped = udp.send_dropped
        if op.status_log:
            # one-way delay variation of the board's status: receive time minus board time,
            # above the fastest status (whose delay is unknown but the smallest)
            d = sorted(rx - st["t"] / 1000.0 for rx, st in op.status_log)
            base = d[0]
            ex = [(x - base) * 1000.0 for x in d]
            res.net_delay_ms = {"p50": round(ex[len(ex) // 2], 1), "p99": round(ex[int(len(ex) * 0.99)], 1),
                                "max": round(ex[-1], 1), "n": len(ex)}
    res.board_diag = (op.status or {}).get("diag")
    if m4:
        # The board's own clock in status.t equals the simulated clock with the virtual
        # board. With a real board it is mapped to the simulator's clock with the offset seen
        # by the fastest status (smallest receive - send), as M3 does for target_points.
        off = 0.0
        if not board and op.status_log:
            off = min(rx - st["t"] / 1000.0 for rx, st in op.status_log)
        errs_t = []
        for rx, st in op.status_log:
            t_board = st["t"] / 1000.0 + off
            if t_board >= args.settle and st.get("target_mm") is not None:
                errs_t.append(abs(st["target_mm"] - m4.target(t_board)))
        if errs_t:
            res.target_err_mean_mm = sum(errs_t) / len(errs_t)
            res.target_err_max_mm = max(errs_t)

    if gb:
        res.game = game_summary(gb, op.status_log, hold_mm, game_cmds)
        res.game["checks"] = [{"check": name, "pass": ok} for name, ok in game_checks(res.game)]
        res.game["pass"] = all(c["pass"] for c in res.game["checks"])
    if game_port:
        game_port.close()

    res.fan_timing = timing.summary()

    timing_path = log_path.with_name(
        log_path.stem + "_fan_timing.csv"
    )

    timing.save(timing_path)

    res.fan_timing_log = str(timing_path)
    res.execution_seconds = time.perf_counter() - started

    return res


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--config", type=Path, default=CONFIG)
    ap.add_argument("--output-dir", type=Path, help="directory for HIL CSV traces")
    ap.add_argument("--scenario", choices=SCENARIOS, default="hold")
    ap.add_argument("--virtual", type=Path, help="path to the vboard program; omit for a real board")
    ap.add_argument("--duration", type=float, default=30.0)
    ap.add_argument("--settle", type=float, default=15.0, help="seconds before measuring / before the step")
    ap.add_argument("--fault-at", "--loss-at", dest="fault_at", type=float, default=10.0,
                    help="failure scenarios: when the failure starts (cleared 1 s later, Reset/Start 1 s after)")
    ap.add_argument("--target", type=float, default=500.0, help="hold target / wave centre, mm")
    ap.add_argument("--step-from", type=float, default=300.0, help="step: first height, mm")
    ap.add_argument("--step-to", type=float, default=500.0, help="step: second height, mm")
    ap.add_argument("--move-at", type=float, default=4.0, help="step: when the ball moves from --target to --step-from, s")
    ap.add_argument("--amp", type=float, default=100.0, help="targets: wave amplitude, mm")
    ap.add_argument("--freq", type=float, default=0.2, help="targets: wave frequency, Hz")
    ap.add_argument("--max-delay", type=float, default=0.150, help="targets: random network delay up to, s")
    ap.add_argument("--noise-mm", type=float, default=1.0)
    ap.add_argument("--drop", type=float, default=0.0, help="fraction of dropped frames")
    ap.add_argument("--model-scale", type=float, default=1.0, help="R3.9 robustness factor")
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--realtime", action="store_true", help="virtual board: run at wall-clock speed")
    ap.add_argument("--no-restart", action="store_true", help="real board: do not restart it before the run")
    ap.add_argument("--manual-start", action="store_true", help="manual scenario: wait for operator Reset and Start")
    ap.add_argument("--net-load", type=float, default=0.0,
                    help="extra UDP datagrams per second to the board (~900 bytes each), Wi-Fi traffic for R3.3")
    ap.add_argument("--plot", action="store_true", help="live plot (implies --realtime); needs matplotlib")
    return ap.parse_args(argv)


def main() -> None:
    args = parse_args()
    if args.plot:
        from live_plot import run_with_plot  # matplotlib only when asked for

        args.realtime = True
        res = run_with_plot(run, args)
    else:
        res = run(args)
    print(json.dumps(res.__dict__, indent=2))


if __name__ == "__main__":
    main()

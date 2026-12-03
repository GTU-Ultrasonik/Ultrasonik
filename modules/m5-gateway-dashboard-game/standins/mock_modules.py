"""Mock M2, M3 and M4 generated from the contract (stand-ins for testing M5 alone).

They send what the real modules send (height 60 Hz, status 30 Hz, model_height and
target_points 30 Hz) and answer every command with an ack, range-checked against
the contract's parameter table. A tiny simulated ball follows the target, so the
graphs, markers and the dashboard-to-ball trace have something real to show.

    python standins/mock_modules.py                  # all three, gateway on 127.0.0.1:5010
    python standins/mock_modules.py --silent m4      # m4 sends data but ignores commands
    python standins/mock_modules.py --only m2,m3     # m4 stays silent (shown offline)

The field `t` is this machine's monotonic clock in ms, so a test on the same
machine can measure the delay to the browser.
"""
from __future__ import annotations

import argparse
import asyncio
import math
import random
import socket
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "shared" / "contract" / "python"))
from ultrasonik_contract import ContractError, jsonmsg, spec  # noqa: E402


def mono_ms() -> int:
    return int(time.monotonic() * 1000)


@dataclass
class Rig:
    """Very small plant: blower speed lags the wanted speed, ball height follows the speed."""
    state: str = "fault"
    fault: str = "power_up"
    mode: str = "hold"
    shape: str = "hold"
    m1_armed: bool = False
    h: float = 0.0
    v: float = 0.0
    rpm: float = 0.0
    target: float = 500.0
    params: dict[str, float] = field(default_factory=lambda: {p["name"]: p["default"] for p in spec.parameters()})
    t_launch: float = 0.0
    wave_t0: float = 0.0
    model_h: float = 0.0
    score: int = 0

    def wanted_target(self, now_s: float) -> float:
        p = self.params
        if self.mode == "game":
            return self.target
        if self.shape == "hold":
            return p["centre_mm"] if p["centre_mm"] else self.params["target_mm"]
        ph = 2 * math.pi * p["freq_hz"] * (now_s - self.wave_t0)
        if self.shape == "sine":
            return p["centre_mm"] + p["amp_up_mm"] * math.sin(ph)
        s = math.sin(ph)
        return p["centre_mm"] + (p["amp_up_mm"] if s >= 0 else p["amp_down_mm"]) * s

    def step(self, dt: float, now_s: float) -> None:
        if self.state in ("launch", "run"):
            self.target = self.wanted_target(now_s)
            err = self.target - self.h
            want = self.params["hover_rpm"] + 2.5 * err - 0.8 * self.v
            if self.state == "launch" and self.h > 30:
                self.state = "run"
        else:
            want = 0.0
        want = max(0.0, min(6000.0, want))
        self.rpm += (want - self.rpm) * min(1.0, dt / 0.1)
        # air push grows with speed; hover at hover_rpm
        acc = 9810.0 * ((self.rpm / max(1.0, self.params["hover_rpm"])) ** 2 - 1.0) * 0.25 - 2.0 * self.v
        self.v += acc * dt
        self.h += self.v * dt
        if self.h <= 0:
            self.h, self.v = 0.0, max(0.0, self.v)
        if self.h >= 950:
            self.h, self.v = 950.0, min(0.0, self.v)
        self.model_h += (self.h - self.model_h) * min(1.0, dt / 0.3)


class Mocks:
    def __init__(self, gateway: tuple[str, int], only: set[str], silent: set[str], seed: int = 1):
        self.gw = gateway
        self.only = only
        self.silent = silent
        self.rig = Rig()
        self.rng = random.Random(seed)
        self.sessions = {m: random.getrandbits(32) for m in ("m2", "m3", "m4")}
        self.frame = 0
        self.socks: dict[str, socket.socket] = {}
        self.commands_seen: dict[str, list[dict[str, Any]]] = {"m2": [], "m3": [], "m4": []}
        self._last_cmd: dict[str, tuple[int, int, dict[str, Any]]] = {}
        ports = spec.ports()
        self.ports = {"m2": ports["m2_command"], "m3": ports["m3_control"], "m4": ports["m4_trajectory"]}

    def bind(self, host: str = "127.0.0.1", ports: dict[str, int] | None = None) -> None:
        for m in ("m2", "m3", "m4"):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind((host, (ports or self.ports)[m]))
            s.setblocking(False)
            self.socks[m] = s
            self.ports[m] = s.getsockname()[1]  # port 0 (tests): the one the OS chose

    def send(self, module: str, msg_type: str, **fields: Any) -> None:
        if module not in self.only:
            return
        msg = jsonmsg.make(msg_type, module, self.sessions[module], mono_ms(), **fields)
        self.socks[module].sendto(jsonmsg.encode(msg), self.gw)

    # ------------------------------------------------------------ commands
    def handle(self, module: str, data: bytes) -> None:
        try:
            cmd = jsonmsg.decode(data)
        except ContractError:
            return
        if cmd.get("type") != "command" or jsonmsg.validate(cmd):
            return
        self.commands_seen[module].append(cmd)
        if module in self.silent or module not in self.only:
            return
        key = (cmd["session"], cmd["request_id"])
        last = self._last_cmd.get(module)
        if last and last[:2] == key:  # repeated: answer again, do not apply twice
            self.send(module, "ack", **last[2])
            return
        ack = self.apply(module, cmd)
        self._last_cmd[module] = (*key, ack)
        self.send(module, "ack", **ack)

    def apply(self, module: str, cmd: dict[str, Any]) -> dict[str, Any]:
        r = self.rig
        c = cmd["cmd"]
        base = {"request_id": cmd["request_id"], "cmd": c, "ok": False, "pending": False}
        if c == "set":
            name, value = cmd["param"], cmd["value"]
            base["param"] = name
            p = spec.parameter(name)
            if p is not None and p["owner"] != module:
                return {**base, "applied": None, "reason": "unknown_param"}
            reason = spec.check_parameter(name, value)
            if reason != "ok":
                return {**base, "applied": r.params.get(name), "reason": reason}
            if module == "m4" and name in ("amp_up_mm", "amp_down_mm", "centre_mm"):
                tmp = dict(r.params, **{name: value})  # M4's feasibility check, simplified
                lo, hi = tmp["centre_mm"] - tmp["amp_down_mm"], tmp["centre_mm"] + tmp["amp_up_mm"]
                if lo < 40 or hi > 900:
                    return {**base, "applied": r.params[name], "reason": "infeasible"}
            r.params[name] = value
            if name == "target_mm":
                r.params["centre_mm"] = value
            return {**base, "ok": True, "applied": value, "reason": "ok"}
        if module == "m3":
            if c == "reset":
                if r.state != "fault":
                    return {**base, "reason": "wrong_state"}
                r.state, r.fault, r.m1_armed = "idle", "none", True
                return {**base, "ok": True, "reason": "ok"}
            if c == "start":
                if r.state != "idle":
                    return {**base, "reason": "wrong_state"}
                r.state, r.t_launch = "launch", time.monotonic()
                return {**base, "ok": True, "reason": "ok"}
            if c == "stop":
                if r.state not in ("launch", "run"):
                    return {**base, "reason": "wrong_state"}
                r.state = "idle"
                return {**base, "ok": True, "reason": "ok"}
            if c == "mode":
                if cmd.get("mode") not in spec.enum("m3_mode"):
                    return {**base, "reason": "unknown_command"}
                if cmd["mode"] == "game" and r.state in ("launch", "run"):
                    return {**base, "reason": "wrong_state"}
                r.mode = cmd["mode"]
                return {**base, "ok": True, "reason": "ok"}
        if module == "m4" and c == "mode":
            if cmd.get("mode") not in spec.enum("shape"):
                return {**base, "reason": "unknown_command"}
            r.shape = cmd["mode"]
            r.wave_t0 = time.monotonic()
            return {**base, "ok": True, "reason": "ok"}
        if module == "m2" and c == "recalibrate":
            return {**base, "ok": True, "reason": "ok"}
        return {**base, "reason": "unknown_command"}

    # ---------------------------------------------------------------- loops
    async def run(self, duration: float | None = None) -> None:
        t0 = time.monotonic()
        last = t0
        next_height = next_30 = t0
        while duration is None or time.monotonic() - t0 < duration:
            now = time.monotonic()
            for m, s in self.socks.items():
                while True:
                    try:
                        data, _ = s.recvfrom(2048)
                    except (BlockingIOError, ConnectionResetError, OSError):
                        break
                    self.handle(m, data)
            self.rig.step(now - last, now)
            last = now
            if now >= next_height:
                next_height += 1 / 60
                self.frame += 1
                h = self.rig.h + self.rng.gauss(0, 1.5)
                valid = self.rig.h >= 0
                self.send("m2", "height", raw_mm=round(h, 1), raw_valid=valid, filt_mm=round(self.rig.h, 1),
                          vel_mm_s=round(self.rig.v, 1), filt_valid=valid, bridged=False, frame=self.frame,
                          capture_us=int(now * 1e6), fps=60.0)
            if now >= next_30:
                next_30 += 1 / 30
                r = self.rig
                self.send("m3", "status", state=r.state, fault=r.fault, mode=r.mode, target_valid=True,
                          target_mm=round(r.target, 1), h_used_mm=round(r.h, 1), n_wanted_rpm=round(r.rpm),
                          rpm=round(r.rpm), bottom_power_pm=round(r.rpm / 6.0), top_power_pm=0, top_level=0,
                          m1_state=2 if r.state in ("launch", "run") else 1, game_phase=0, game_score=r.score,
                          ball_stuck=False)
                tm = mono_ms()
                self.send("m4", "target_points", points=[{"t": tm + 33 * i, "h": round(r.wanted_target(
                    now + 0.033 * i), 1), "ff": 0, "top": 0} for i in range(7)])
                self.send("m4", "model_height", h_mm=round(r.model_h, 1), valid=True, reset=False)
            await asyncio.sleep(0.002)

    def close(self) -> None:
        for s in self.socks.values():
            s.close()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gateway", default="127.0.0.1:5010")
    ap.add_argument("--only", default="m2,m3,m4")
    ap.add_argument("--silent", default="", help="modules that ignore commands")
    ap.add_argument("--duration", type=float, default=None)
    args = ap.parse_args()
    host, port = args.gateway.rsplit(":", 1)
    mocks = Mocks((host, int(port)), set(filter(None, args.only.split(","))), set(filter(None, args.silent.split(","))))
    mocks.bind()
    print("mock modules running; Ctrl+C to stop", flush=True)
    try:
        asyncio.run(mocks.run(args.duration))
    except KeyboardInterrupt:
        pass
    finally:
        mocks.close()


if __name__ == "__main__":
    main()

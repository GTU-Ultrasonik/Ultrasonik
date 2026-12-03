"""Gateway logic, independent of sockets so that it can be tested directly.

Data flow (Figure 14 of the project documentation):
  rig datagram -> parse (malformed: dropped, counted, logged) -> session log
               -> forwarding to browsers (<= 30/s, newest value per sender and type)
               -> ack: resolves the waiting command -> cmd_state + marker (never dropped)
  browser cmd  -> only from the client holding control, never in replay mode
               -> command to the owning module(s) -> waits up to 500 ms for the ack

The gateway never range-checks parameters itself (the owning module does and
answers with an ack); it only refuses what it cannot route.
"""
from __future__ import annotations

import itertools
import math
import random
from dataclasses import dataclass, field
from typing import Any, Callable

from . import contract_path  # noqa: F401
from .config import GatewayConfig
from .session_log import SessionLog
from ultrasonik_contract import ContractError, jsonmsg, spec

MODULES = ("m2", "m3", "m4")
EVENT_TYPES = ("ack", "marker", "health")


@dataclass
class Client:
    cid: int
    send: Callable[[dict[str, Any]], None]
    label: str = ""


@dataclass
class SubCommand:
    module: str
    request_id: int
    msg: dict[str, Any]
    ack: dict[str, Any] | None = None


@dataclass
class PendingCommand:
    client: int
    client_req: Any
    cmd: str
    param: str | None
    value: Any
    mode: str | None
    deadline: float
    subs: list[SubCommand] = field(default_factory=list)
    previous: Any = None


@dataclass
class ModuleStats:
    last_rx: float | None = None
    msgs: int = 0
    session: int | None = None
    restarts: int = 0


class Gateway:
    def __init__(self, cfg: GatewayConfig, send_udp: Callable[[bytes, tuple[str, int]], None],
                 clock: Callable[[], float], log: SessionLog | None = None, replay: bool = False):
        self.cfg = cfg
        self._send_udp = send_udp
        self.clock = clock  # ms, monotonic, gateway session time
        self.log = log
        self.replay = replay
        self.session = random.getrandbits(32)
        self.clients: dict[int, Client] = {}
        self.controller: int | None = None
        self._cid = itertools.count(1)
        self._req = itertools.count(1)
        self.pending: dict[tuple[str, int], PendingCommand] = {}
        self.latest: dict[tuple[str, str], dict[str, Any]] = {}
        self.modules: dict[str, ModuleStats] = {m: ModuleStats() for m in MODULES}
        self.params: dict[str, Any] = {p["name"]: None for p in spec.parameters()}
        self.received = 0
        self.dropped = 0
        self.drop_reasons: dict[str, int] = {}
        self.forwarded = 0
        self.udp_sent = 0
        self.udp_blocked = 0
        self._last_health = -math.inf
        # address each module last sent from: used when its host is "auto" in the configuration
        self.learned: dict[str, str | None] = {m: None for m in MODULES}

    # ------------------------------------------------------------------ rig side
    def on_datagram(self, data: bytes, addr: tuple[str, int] | None = None) -> None:
        rx = self.clock()
        self.received += 1
        try:
            msg = jsonmsg.decode(data)
            problems = jsonmsg.validate(msg)
            if problems:
                raise ContractError(problems[0])
        except ContractError as exc:
            reason = str(exc).split(":")[0] or "malformed"
            self.dropped += 1
            self.drop_reasons[reason] = self.drop_reasons.get(reason, 0) + 1
            if self.log:
                self.log.write(rx, "note", "gateway", {"type": "dropped", "reason": str(exc)[:120],
                                                       "len": len(data), "from": f"{addr[0]}:{addr[1]}" if addr else ""})
            return
        if addr is not None and msg["src"] in self.learned:
            self.learned[msg["src"]] = addr[0]
        self.on_message(msg, rx)

    def on_message(self, msg: dict[str, Any], rx: float) -> None:
        """A valid rig message (live, or from a replayed log)."""
        src = msg["src"]
        if self.log:
            self.log.write(rx, "in", src, msg)
        st = self.modules.get(src)
        if st is not None:
            if st.session is not None and st.session != msg["session"]:
                st.restarts += 1
            st.session = msg["session"]
            st.last_rx = rx
            st.msgs += 1
        if msg["type"] == "ack":
            self._on_ack(msg, rx)
        elif msg["type"] in ("marker", "health"):
            self._broadcast({"ws": "event", "rx": rx, "msg": msg})
        else:
            self.latest[(msg["type"], src)] = {"rx": rx, "msg": msg}

    # ------------------------------------------------------------- browser side
    def connect(self, send: Callable[[dict[str, Any]], None], label: str = "") -> int:
        cid = next(self._cid)
        self.clients[cid] = Client(cid, send, label)
        send({"ws": "hello", "client": cid, "contract": spec.version(), "replay": self.replay,
              "controller": self.controller, "params": self.params,
              "parameters": spec.parameters(), "read_only": spec.read_only_limits(),
              "modes": spec.enum("dashboard_mode"), "rx": self.clock()})
        send(self._health_event())
        return cid

    def disconnect(self, cid: int) -> None:
        self.clients.pop(cid, None)
        if self.controller == cid:
            self._set_controller(None)

    def on_client(self, cid: int, obj: Any) -> None:
        client = self.clients.get(cid)
        if client is None:
            return
        if not isinstance(obj, dict):
            client.send({"ws": "error", "reason": "bad_request"})
            return
        kind = obj.get("ws")
        if kind == "control":
            action = obj.get("action")
            if action == "take":
                if self.controller in (None, cid):
                    self._set_controller(cid)
                else:
                    client.send({"ws": "error", "reason": "control_held", "controller": self.controller})
            elif action == "release":
                if self.controller == cid:
                    self._set_controller(None)
            else:
                client.send({"ws": "error", "reason": "bad_request"})
        elif kind == "cmd":
            self._on_client_cmd(client, obj)
        elif kind == "ping":
            client.send({"ws": "pong", "rx": self.clock(), "echo": obj.get("echo")})
        else:
            client.send({"ws": "error", "reason": "bad_request"})

    def _set_controller(self, cid: int | None) -> None:
        self.controller = cid
        if self.log:
            self.log.write(self.clock(), "note", "gateway", {"type": "control", "controller": cid})
        self._broadcast({"ws": "control", "controller": cid})

    def _refuse(self, client: Client, req: Any, reason: str, **extra: Any) -> None:
        client.send({"ws": "cmd_state", "client_req": req, "state": "refused", "reason": reason, **extra})

    def _on_client_cmd(self, client: Client, obj: dict[str, Any]) -> None:
        req = obj.get("client_req")
        if self.replay:
            client.send({"ws": "error", "reason": "replay_mode"})
            self._refuse(client, req, "replay_mode")
            return
        if self.controller != client.cid:
            client.send({"ws": "error", "reason": "not_controller"})
            self._refuse(client, req, "not_controller")
            return
        cmd = obj.get("cmd")
        table = spec.commands()
        param = obj.get("param") if cmd == "set" else None
        value = obj.get("value") if cmd == "set" else None
        mode = obj.get("mode") if cmd == "mode" else None
        targets: list[tuple[str, dict[str, Any]]] = []
        if cmd == "set":
            p = spec.parameter(param) if isinstance(param, str) else None
            ro = {lim["name"]: lim["owner"] for lim in spec.read_only_limits()}
            if p is not None:
                owner = p["owner"]
            elif isinstance(param, str) and param in ro:
                owner = ro[param]  # sent anyway: the owner refuses it ("read_only")
            else:
                self._refuse(client, req, "unknown_param", param=param)
                return
            if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
                self._refuse(client, req, "not_a_number", param=param)
                return
            targets.append((owner, {"cmd": "set", "param": param, "value": value}))
        elif cmd == "mode":
            mapping = table["mode"]["map"].get(mode) if isinstance(mode, str) else None
            if mapping is None:
                self._refuse(client, req, "unknown_mode")
                return
            for module, module_mode in mapping.items():
                targets.append((module, {"cmd": "mode", "mode": module_mode}))
        elif isinstance(cmd, str) and cmd in table:
            targets.append((table[cmd]["owner"], {"cmd": cmd}))
        else:
            self._refuse(client, req, "unknown_command")
            return

        missing = [m for m, _ in targets if self.destination(m) is None]
        if missing:
            self._refuse(client, req, "module_address_unknown", modules=missing)
            return
        now = self.clock()
        pc = PendingCommand(client.cid, req, cmd, param, value, mode, now + self.cfg.ack_timeout_ms,
                            previous=self.params.get(param) if param else None)
        for module, body in targets:
            rid = next(self._req) & 0xFFFFFFFF
            msg = jsonmsg.make("command", "m5", self.session, int(now), request_id=rid, **body)
            pc.subs.append(SubCommand(module, rid, msg))
            self.pending[(module, rid)] = pc
        self._broadcast({"ws": "cmd_state", "client_req": req, "client": client.cid, "state": "pending",
                         "cmd": cmd, "param": param, "value": value, "mode": mode})
        for sub in pc.subs:
            self._send_command(sub.module, sub.msg, now)

    def destination(self, module: str) -> tuple[str, int] | None:
        """Configured address, or with host "auto" the address the module last sent from."""
        dest = self.cfg.destinations.get(module)
        if dest is None:
            return None
        host, port = dest
        if host == "auto":
            learned = self.learned.get(module)
            return (learned, port) if learned else None
        return host, port

    def _send_command(self, module: str, msg: dict[str, Any], now: float) -> None:
        if self.replay:  # belt and braces: replay never reaches the rig
            self.udp_blocked += 1
            return
        dest = self.destination(module)
        if dest is None:
            return
        if self.log:
            self.log.write(now, "out", module, msg)
        self._send_udp(jsonmsg.encode(msg), dest)
        self.udp_sent += 1

    def _on_ack(self, ack: dict[str, Any], rx: float) -> None:
        self._broadcast({"ws": "event", "rx": rx, "msg": ack})
        pc = self.pending.pop((ack["src"], ack["request_id"]), None)
        if pc is None:
            return  # late (already unconfirmed) or not ours
        for sub in pc.subs:
            if sub.module == ack["src"] and sub.request_id == ack["request_id"]:
                sub.ack = ack
        if any(s.ack is None for s in pc.subs):
            return
        self._finish(pc, rx)

    def _finish(self, pc: PendingCommand, now: float) -> None:
        acks = [s.ack for s in pc.subs]
        missing = [s.module for s in pc.subs if s.ack is None]
        for s in pc.subs:
            self.pending.pop((s.module, s.request_id), None)
        base = {"ws": "cmd_state", "client_req": pc.client_req, "client": pc.client, "cmd": pc.cmd,
                "param": pc.param, "value": pc.value, "mode": pc.mode}
        if missing:
            self._broadcast({**base, "state": "unconfirmed", "reason": "no_ack", "modules": missing,
                             "previous": pc.previous})
            return
        refused = [a for a in acks if a is not None and not a.get("ok")]
        if refused:
            a = refused[0]
            applied = a.get("applied", pc.previous)
            if pc.param and applied is not None:
                self.params[pc.param] = applied
            self._broadcast({**base, "state": "refused", "reason": a.get("reason", "?"), "applied": applied,
                             "module": a["src"]})
            return
        first = acks[0] or {}
        applied = first.get("applied", pc.value)
        old = self.params.get(pc.param) if pc.param else None
        if pc.param:
            self.params[pc.param] = applied
        self._broadcast({**base, "state": "confirmed", "reason": first.get("reason", "ok"), "applied": applied,
                         "pending": any(bool(a and a.get("pending")) for a in acks)})
        label = self._label(pc, old, applied)
        marker = jsonmsg.make("marker", "m5", self.session, int(now), request_id=pc.subs[0].request_id,
                              label=label, param=pc.param or pc.cmd, value=applied if pc.param else None,
                              module=",".join(s.module for s in pc.subs))
        if self.log:
            self.log.write(now, "out", "browser", marker)
        self._broadcast({"ws": "event", "rx": now, "msg": marker})

    @staticmethod
    def _label(pc: PendingCommand, old: Any, new: Any) -> str:
        if pc.cmd == "set":
            def fmt(v: Any) -> str:
                return f"{v:g}" if isinstance(v, (int, float)) and not isinstance(v, bool) else str(v)
            if old is None:  # value before the first confirmed change is not known
                return f"{pc.param} → {fmt(new)}"
            return f"{pc.param} {fmt(old)} → {fmt(new)}"
        if pc.cmd == "mode":
            return f"mode {pc.mode}"
        return pc.cmd

    # ------------------------------------------------------------------ timers
    def check_timeouts(self) -> None:
        """Called often (every few ms) so a missing ack shows at 500 ms, not up to a tick later."""
        now = self.clock()
        expired = {id(pc): pc for pc in self.pending.values() if pc.deadline <= now}
        for pc in expired.values():
            self._finish(pc, now)

    def tick(self) -> None:
        """Called at the forwarding rate (30 Hz)."""
        self.check_timeouts()
        now = self.clock()
        if self.latest:
            items = sorted(self.latest.values(), key=lambda it: it["rx"])
            self.latest = {}
            self.forwarded += len(items)
            self._broadcast({"ws": "data", "items": items}, droppable=True)
        if now - self._last_health >= self.cfg.health_period_ms:
            self._last_health = now
            ev = self._health_event()
            if self.log:
                self.log.write(now, "out", "browser", ev["msg"])
            self._broadcast(ev)

    def module_online(self, module: str) -> bool:
        st = self.modules[module]
        return st.last_rx is not None and self.clock() - st.last_rx < self.cfg.offline_ms

    def _health_event(self) -> dict[str, Any]:
        now = self.clock()
        mods = {}
        for m, st in self.modules.items():
            mods[m] = {"online": self.module_online(m),
                       "age_ms": None if st.last_rx is None else round(now - st.last_rx),
                       "msgs": st.msgs, "restarts": st.restarts}
        mods["gateway"] = {"online": True, "dropped": self.dropped, "clients": len(self.clients),
                           "replay": self.replay, "udp_sent": self.udp_sent}
        msg = jsonmsg.make("health", "m5", self.session, int(now), modules=mods)
        return {"ws": "event", "rx": now, "msg": msg}

    def _broadcast(self, obj: dict[str, Any], droppable: bool = False) -> None:
        if droppable:
            obj = {**obj, "_droppable": True}
        for c in list(self.clients.values()):
            c.send(obj)

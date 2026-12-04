"""Gateway process: UDP from the rig, HTTP + WebSocket for browsers, session log, replay.

    python src/gateway/server.py [--config config/gateway.json]
    python src/gateway/server.py --replay logs/session_....jsonl [--speed 1]

Open http://localhost:8080/ for the dashboard (built with `npm run build` in
src/dashboard). In replay mode no command is ever sent to a module.
"""
from __future__ import annotations

import argparse
import asyncio
import json
import logging
import signal
import socket
import sys
import time
from pathlib import Path
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    __package__ = "gateway"

from aiohttp import WSMsgType, web  # noqa: E402

from .config import GatewayConfig  # noqa: E402
from .core import Gateway  # noqa: E402
from .session_log import SessionLog, read_log  # noqa: E402

log = logging.getLogger("gateway")

CLIENT_QUEUE_MAX = 200  # data frames beyond this are dropped for a slow browser; events never


def _windows_timer_1ms(enable: bool) -> bool:
    """On Windows, sleeps and loop timeouts round to the system timer (about 15.6 ms by
    default), which made replay timing ~15 ms late and spread out the 30 Hz forwarding.
    timeBeginPeriod(1) asks for 1 ms while the gateway runs; every call is matched by
    timeEndPeriod in stop(). Elsewhere this does nothing."""
    if sys.platform != "win32":
        return False
    try:
        import ctypes
        winmm = ctypes.WinDLL("winmm")
        return (winmm.timeBeginPeriod(1) if enable else winmm.timeEndPeriod(1)) == 0
    except (OSError, AttributeError):
        return False


class UdpProtocol(asyncio.DatagramProtocol):
    def __init__(self, gw: "GatewayServer"):
        self.gw = gw
        self.transport: asyncio.DatagramTransport | None = None

    def connection_made(self, transport):  # type: ignore[override]
        self.transport = transport

    def datagram_received(self, data: bytes, addr):  # type: ignore[override]
        self.gw.core.on_datagram(data, addr)

    def error_received(self, exc):  # type: ignore[override]
        log.debug("udp error: %s", exc)


class GatewayServer:
    def __init__(self, cfg: GatewayConfig, replay_file: Path | None = None, speed: float = 1.0,
                 loop_replay: bool = False):
        self.cfg = cfg
        self.replay_file = replay_file
        self.speed = speed
        self.loop_replay = loop_replay
        self._t0 = time.monotonic()
        self.session_log = SessionLog(cfg.log_dir, extra={"replay_of": replay_file.name} if replay_file else None) \
            if cfg.log_enabled else None
        self.core = Gateway(cfg, self._send_udp, self.clock, self.session_log, replay=replay_file is not None)
        self.udp: UdpProtocol | None = None
        self.queues: dict[int, asyncio.Queue] = {}
        self.sockets: set[web.WebSocketResponse] = set()
        self.runner: web.AppRunner | None = None
        self._tasks: list[asyncio.Task] = []
        self.replay_done = asyncio.Event()

    def clock(self) -> float:
        return (time.monotonic() - self._t0) * 1000.0

    def _send_udp(self, data: bytes, dest: tuple[str, int]) -> None:
        if self.udp and self.udp.transport:
            self.udp.transport.sendto(data, dest)

    # ---------------------------------------------------------------- browsers
    async def ws_handler(self, request: web.Request) -> web.WebSocketResponse:
        ws = web.WebSocketResponse(heartbeat=5.0, max_msg_size=64 * 1024)
        await ws.prepare(request)
        queue: asyncio.Queue = asyncio.Queue()

        def send(obj: dict[str, Any]) -> None:
            if obj.get("_droppable"):
                if queue.qsize() >= CLIENT_QUEUE_MAX:
                    return
                obj = {k: v for k, v in obj.items() if k != "_droppable"}
            queue.put_nowait(obj)

        cid = self.core.connect(send, label=request.remote or "")
        self.queues[cid] = queue
        self.sockets.add(ws)

        async def writer() -> None:
            while True:
                obj = await queue.get()
                await ws.send_str(json.dumps(obj, separators=(",", ":"), allow_nan=False))

        wtask = asyncio.create_task(writer())
        try:
            async for m in ws:
                if m.type == WSMsgType.TEXT:
                    try:
                        obj = json.loads(m.data)
                    except ValueError:
                        obj = None
                    self.core.on_client(cid, obj)
                elif m.type in (WSMsgType.ERROR, WSMsgType.CLOSE):
                    break
        finally:
            wtask.cancel()
            self.core.disconnect(cid)
            self.queues.pop(cid, None)
            self.sockets.discard(ws)
        return ws

    async def index(self, request: web.Request) -> web.StreamResponse:
        page = self.cfg.web_dir / "index.html"
        if page.exists():
            return web.FileResponse(page)
        return web.Response(text="Ultrasonik gateway is running. Dashboard not built: run `npm run build` "
                                 "in modules/m5-gateway-dashboard-game/src/dashboard.\n", content_type="text/plain")

    async def status(self, request: web.Request) -> web.Response:
        c = self.core
        return web.json_response({"clients": len(c.clients), "controller": c.controller, "dropped": c.dropped,
                                  "drop_reasons": c.drop_reasons, "forwarded": c.forwarded, "udp_sent": c.udp_sent,
                                  "udp_blocked": c.udp_blocked, "replay": c.replay,
                                  "log": str(self.session_log.path) if self.session_log else None,
                                  "modules": {m: {"online": c.module_online(m), "msgs": s.msgs}
                                              for m, s in c.modules.items()}})

    def make_app(self) -> web.Application:
        app = web.Application()
        app.router.add_get("/ws", self.ws_handler)
        app.router.add_get("/api/status", self.status)
        app.router.add_get("/", self.index)
        if self.cfg.web_dir.exists():
            app.router.add_static("/", self.cfg.web_dir, show_index=False)
        return app

    # ------------------------------------------------------------------ timers
    async def ticker(self) -> None:
        period = 1.0 / self.cfg.forward_hz
        nxt = time.monotonic()
        while True:
            nxt += period
            self.core.tick()
            while True:  # ack timeouts are checked every 5 ms between forwarding ticks
                left = nxt - time.monotonic()
                if left <= 0:
                    break
                await asyncio.sleep(min(0.005, left))
                if self.core.pending:
                    self.core.check_timeouts()

    async def replayer(self) -> None:
        """Plays a session log at its original timing (scaled by --speed)."""
        assert self.replay_file is not None
        while True:
            _, records = read_log(self.replay_file)
            start_wall = time.monotonic()
            first: float | None = None
            for rec in records:
                rx = float(rec.get("rx", 0.0))
                if first is None:
                    first = rx
                due = start_wall + (rx - first) / 1000.0 / self.speed
                delay = due - time.monotonic()
                if delay > 0:
                    await asyncio.sleep(delay)
                msg = rec["msg"]
                if rec.get("dir") == "in":
                    self.core.on_message(msg, self.clock())
                elif rec.get("dir") == "out" and msg.get("type") == "marker":
                    self.core._broadcast({"ws": "event", "rx": self.clock(), "msg": msg})
                    if self.session_log:
                        self.session_log.write(self.clock(), "out", "browser", msg)
            if not self.loop_replay:
                break
        self.replay_done.set()

    async def start(self) -> None:
        self._timer_1ms = _windows_timer_1ms(True)
        loop = asyncio.get_running_loop()
        if self.replay_file is None:
            _, self.udp = await loop.create_datagram_endpoint(lambda: UdpProtocol(self),
                                                               local_addr=(self.cfg.bind_host, self.cfg.gateway_port))
            # port 0 (tests): learn the port the OS chose
            self.cfg.gateway_port = self.udp.transport.get_extra_info("sockname")[1]
            # a larger receive buffer rides out bursts (Windows' default is small)
            sock = self.udp.transport.get_extra_info("socket")
            if sock is not None:
                try:
                    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 * 1024 * 1024)
                except OSError:
                    pass
        self.runner = web.AppRunner(self.make_app(), access_log=None)
        await self.runner.setup()
        site = web.TCPSite(self.runner, self.cfg.http_host, self.cfg.http_port, reuse_address=True)
        await site.start()
        server = getattr(site, "_server", None)
        if server is not None and server.sockets:
            self.cfg.http_port = server.sockets[0].getsockname()[1]
        self._tasks.append(asyncio.create_task(self.ticker()))
        if self.replay_file is not None:
            self._tasks.append(asyncio.create_task(self.replayer()))
        log.info("gateway: udp %s, http %s, log %s", self.cfg.gateway_port, self.cfg.http_port,
                 self.session_log.path if self.session_log else "off")

    async def stop(self) -> None:
        for t in self._tasks:
            t.cancel()
        if self.udp and self.udp.transport:
            self.udp.transport.close()
        # close browser sockets first, otherwise cleanup waits for them to leave
        for ws in list(self.sockets):
            await ws.close(code=1001, message=b"gateway stopping")
        if self.runner:
            await self.runner.cleanup()
        if self.session_log:
            self.session_log.close()
        if getattr(self, "_timer_1ms", False):
            _windows_timer_1ms(False)
            self._timer_1ms = False


async def amain(args: argparse.Namespace) -> None:
    cfg = GatewayConfig.load(args.config)
    if args.http_port:
        cfg.http_port = args.http_port
    if args.udp_port:
        cfg.gateway_port = args.udp_port
    if args.log_dir:
        cfg.log_dir = args.log_dir
    if args.no_log:
        cfg.log_enabled = False
    srv = GatewayServer(cfg, args.replay, args.speed, args.loop)
    await srv.start()
    print(f"READY http={cfg.http_port} udp={cfg.gateway_port}"
          f" log={srv.session_log.path if srv.session_log else 'off'}", flush=True)
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, stop.set)
        except (NotImplementedError, RuntimeError):  # Windows: Ctrl+C raises KeyboardInterrupt
            pass
    waiters = [asyncio.create_task(stop.wait())]
    if args.replay and args.exit_after_replay:
        waiters.append(asyncio.create_task(srv.replay_done.wait()))
    try:
        await asyncio.wait(waiters, return_when=asyncio.FIRST_COMPLETED)
    finally:
        await srv.stop()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", type=Path, default=None)
    ap.add_argument("--replay", type=Path, default=None, help="play a session log instead of listening to the rig")
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--loop", action="store_true", help="repeat the replay")
    ap.add_argument("--exit-after-replay", action="store_true")
    ap.add_argument("--http-port", type=int, default=None)
    ap.add_argument("--udp-port", type=int, default=None)
    ap.add_argument("--log-dir", type=Path, default=None)
    ap.add_argument("--no-log", action="store_true")
    args = ap.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
    try:
        asyncio.run(amain(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

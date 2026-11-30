"""Shared helpers: import paths, a measurement recorder for the report, the
in-process gateway + mock-module harness, and a WebSocket test browser."""
from __future__ import annotations

import asyncio
import json
import os
import sys
import time
from pathlib import Path
from typing import Any

import pytest

MODULE = Path(__file__).resolve().parents[2]
REPO = MODULE.parents[1]
for p in (MODULE / "src", MODULE / "standins", REPO / "shared" / "contract" / "python"):
    if str(p) not in sys.path:
        sys.path.insert(0, str(p))

LONG = os.environ.get("M5_LONG") == "1"  # full durations from the documentation (10 min)


@pytest.fixture
def record(request):
    """record(req, limit, value, passed, note) -> appended to $M5_RESULTS for the report."""
    out = os.environ.get("M5_RESULTS")

    def _rec(req: str, limit: str, value: Any, passed: bool, note: str = "") -> None:
        if not out:
            return
        with open(out, "a", encoding="utf-8") as fh:
            fh.write(json.dumps({"req": req, "test": request.node.name, "limit": limit, "value": value,
                                 "pass": bool(passed), "note": note}) + "\n")
    return _rec


class Browser:
    """A WebSocket client that behaves like the dashboard."""

    def __init__(self, session, url: str, clock):
        self.session = session
        self.url = url
        self.clock = clock  # gateway clock (same process)
        self.ws = None
        self.msgs: list[tuple[float, dict]] = []
        self.task = None
        self.hello: dict | None = None

    async def connect(self) -> "Browser":
        self.ws = await self.session.ws_connect(self.url)
        self.task = asyncio.create_task(self._reader())
        for _ in range(200):
            if self.hello:
                break
            await asyncio.sleep(0.01)
        return self

    async def _reader(self) -> None:
        async for m in self.ws:
            o = json.loads(m.data)
            if o.get("ws") == "hello":
                self.hello = o
            self.msgs.append((self.clock(), o))

    async def send(self, **obj) -> None:
        await self.ws.send_json(obj)

    def of(self, kind: str) -> list[dict]:
        return [o for _, o in self.msgs if o.get("ws") == kind]

    def events(self, typ: str) -> list[dict]:
        return [o["msg"] for o in self.of("event") if o["msg"]["type"] == typ]

    async def wait_for(self, pred, timeout: float = 3.0):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            for t, o in self.msgs:
                if pred(o):
                    return t, o
            await asyncio.sleep(0.005)
        return None

    async def close(self) -> None:
        if self.ws is not None:
            await self.ws.close()
        if self.task:
            self.task.cancel()


class Harness:
    """Gateway (in this process, OS-chosen ports) + mock modules, all on 127.0.0.1."""

    def __init__(self, tmp: Path, only=("m2", "m3", "m4"), silent=(), replay: Path | None = None,
                 log: bool = True, speed: float = 1.0):
        from gateway.config import GatewayConfig
        from gateway.server import GatewayServer
        from mock_modules import Mocks
        self.tmp = tmp
        self.mocks = None
        cfg = GatewayConfig.load()
        cfg.bind_host = cfg.http_host = "127.0.0.1"
        cfg.gateway_port = 0
        cfg.http_port = 0
        cfg.log_dir = tmp / "logs"
        cfg.log_enabled = log
        cfg.web_dir = tmp / "no_web"
        self.cfg = cfg
        # mocks always exist: in replay they do not run and only count what reaches their ports
        self.mocks = Mocks(("127.0.0.1", 0), set(only), set(silent))
        self.mocks.bind("127.0.0.1", {"m2": 0, "m3": 0, "m4": 0})
        cfg.destinations = {m: ("127.0.0.1", self.mocks.ports[m]) for m in ("m2", "m3", "m4")}
        self.server = GatewayServer(cfg, replay, speed)
        self._mock_task = None
        self.replay = replay

    async def start(self, run_mocks: bool = True) -> "Harness":
        await self.server.start()
        self.mocks.gw = ("127.0.0.1", self.cfg.gateway_port)
        if run_mocks and self.replay is None:
            self._mock_task = asyncio.create_task(self.mocks.run())
        return self

    @property
    def url(self) -> str:
        return f"http://127.0.0.1:{self.cfg.http_port}/ws"

    @property
    def core(self):
        return self.server.core

    async def browser(self, session) -> Browser:
        return await Browser(session, self.url, self.server.clock).connect()

    async def stop(self) -> None:
        if self._mock_task:
            self._mock_task.cancel()
            try:
                await self._mock_task
            except asyncio.CancelledError:
                pass
        await self.server.stop()
        self.mocks.close()


def run(coro):
    return asyncio.run(coro)

"""Records fixtures/session_demo.jsonl: a session with the mock modules and known
parameter changes at known times. Used by the replay, marker and trace tests.

    python standins/record_demo_session.py [--out fixtures/session_demo.jsonl] [--seconds 24]

Script (seconds after start): 0.5 take control, 1 reset, 1.5 start, 6 target_mm
500 -> 300 (hold), 11 mode sine, 13 freq_hz 0.4, 17 amp_up_mm 100, 21 stop.
"""
from __future__ import annotations

import argparse
import asyncio
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "src"))
sys.path.insert(0, str(HERE))

import aiohttp  # noqa: E402

from gateway.config import GatewayConfig  # noqa: E402
from gateway.server import GatewayServer  # noqa: E402
from mock_modules import Mocks  # noqa: E402

SCRIPT = [
    (1.0, {"cmd": "reset"}),
    (1.5, {"cmd": "start"}),
    (6.0, {"cmd": "set", "param": "target_mm", "value": 300}),
    (11.0, {"cmd": "mode", "mode": "sine"}),
    (13.0, {"cmd": "set", "param": "freq_hz", "value": 0.4}),
    (17.0, {"cmd": "set", "param": "amp_up_mm", "value": 100}),
    (21.0, {"cmd": "stop"}),
]


async def record(out: Path, seconds: float) -> None:
    tmp = Path(tempfile.mkdtemp())
    cfg = GatewayConfig.load()
    cfg.bind_host = cfg.http_host = "127.0.0.1"
    cfg.gateway_port = cfg.http_port = 0
    cfg.log_dir = tmp
    mocks = Mocks(("127.0.0.1", 0), {"m2", "m3", "m4"}, set(), seed=4)
    mocks.bind("127.0.0.1", {"m2": 0, "m3": 0, "m4": 0})
    cfg.destinations = {m: ("127.0.0.1", mocks.ports[m]) for m in ("m2", "m3", "m4")}
    srv = GatewayServer(cfg)
    await srv.start()
    mocks.gw = ("127.0.0.1", cfg.gateway_port)
    task = asyncio.create_task(mocks.run())
    loop = asyncio.get_running_loop()
    t0 = loop.time()
    try:
        async with aiohttp.ClientSession() as s:
            async with s.ws_connect(f"http://127.0.0.1:{cfg.http_port}/ws") as ws:
                await asyncio.sleep(0.5)
                await ws.send_json({"ws": "control", "action": "take"})
                for i, (at, cmd) in enumerate(SCRIPT):
                    await asyncio.sleep(max(0.0, t0 + at - loop.time()))
                    await ws.send_json({"ws": "cmd", "client_req": i, **cmd})
                await asyncio.sleep(max(0.0, t0 + seconds - loop.time()))
    finally:
        task.cancel()
        await srv.stop()
        mocks.close()
    out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(srv.session_log.path, out)
    shutil.rmtree(tmp, ignore_errors=True)
    print(f"wrote {out} ({out.stat().st_size // 1024} KiB)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, default=HERE.parent / "fixtures" / "session_demo.jsonl")
    ap.add_argument("--seconds", type=float, default=24.0)
    args = ap.parse_args()
    asyncio.run(record(args.out, args.seconds))


if __name__ == "__main__":
    main()

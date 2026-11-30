"""Gateway + mock M2/M3/M4 in one process: the M5 demo without the rig.

    python standins/dev_stack.py                         # http://localhost:8080
    python standins/dev_stack.py --replay fixtures/session_demo.jsonl --loop
    python standins/dev_stack.py --http-port 8090 --silent m4

Mock modules listen on free ports chosen by the OS, so nothing clashes with a
real module on this machine. Prints READY when serving.
"""
from __future__ import annotations

import argparse
import asyncio
import signal
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "src"))
sys.path.insert(0, str(HERE))

from gateway.config import GatewayConfig  # noqa: E402
from gateway.server import GatewayServer  # noqa: E402
from mock_modules import Mocks  # noqa: E402


async def amain(args: argparse.Namespace) -> None:
    cfg = GatewayConfig.load()
    cfg.http_host = args.host
    cfg.http_port = args.http_port
    cfg.bind_host = "127.0.0.1"
    cfg.gateway_port = 0
    cfg.log_enabled = not args.no_log
    if args.log_dir:
        cfg.log_dir = args.log_dir
    if args.web_dir:
        cfg.web_dir = args.web_dir
    mocks = Mocks(("127.0.0.1", 0), set(filter(None, args.only.split(","))),
                  set(filter(None, args.silent.split(","))))
    mocks.bind("127.0.0.1", {"m2": 0, "m3": 0, "m4": 0})
    cfg.destinations = {m: ("127.0.0.1", mocks.ports[m]) for m in ("m2", "m3", "m4")}
    srv = GatewayServer(cfg, args.replay, args.speed, args.loop)
    await srv.start()
    mocks.gw = ("127.0.0.1", cfg.gateway_port)
    tasks = []
    if args.replay is None:
        tasks.append(asyncio.create_task(mocks.run()))
    print(f"READY http://{args.host}:{cfg.http_port}/  log={srv.session_log.path if srv.session_log else 'off'}",
          flush=True)
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, stop.set)
        except (NotImplementedError, RuntimeError):
            pass
    waits = [asyncio.create_task(stop.wait())]
    if args.duration:
        waits.append(asyncio.create_task(asyncio.sleep(args.duration)))
    try:
        await asyncio.wait(waits, return_when=asyncio.FIRST_COMPLETED)
    finally:
        for t in tasks:
            t.cancel()
        await srv.stop()
        mocks.close()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--http-port", type=int, default=8080)
    ap.add_argument("--only", default="m2,m3,m4")
    ap.add_argument("--silent", default="")
    ap.add_argument("--replay", type=Path, default=None)
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--loop", action="store_true")
    ap.add_argument("--duration", type=float, default=None)
    ap.add_argument("--log-dir", type=Path, default=None)
    ap.add_argument("--web-dir", type=Path, default=None)
    ap.add_argument("--no-log", action="store_true")
    args = ap.parse_args()
    try:
        asyncio.run(amain(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

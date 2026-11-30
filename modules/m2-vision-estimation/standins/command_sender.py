"""Stand-in for M5: sends one command to M2 and prints the ack and the round-trip time.

    python standins/command_sender.py set filter_strength 0.5
    python standins/command_sender.py set threshold 160
    python standins/command_sender.py recalibrate
"""
from __future__ import annotations

import argparse
import itertools
import json
import os
import socket
import time

_ids = itertools.count(int.from_bytes(os.urandom(2), "little"))
SESSION = int.from_bytes(os.urandom(4), "little")


def send(cmd: str, param: str | None = None, value=None, host="127.0.0.1", port=5003, timeout=0.5,
         request_id: int | None = None) -> tuple[dict | None, float]:
    msg = {"type": "command", "src": "m5", "session": SESSION, "t": int(time.monotonic() * 1000),
           "request_id": next(_ids) if request_id is None else request_id, "cmd": cmd}
    if param is not None:
        msg["param"], msg["value"] = param, value
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    t0 = time.perf_counter()
    s.sendto(json.dumps(msg).encode(), (host, port))
    try:
        data, _ = s.recvfrom(2048)
        return json.loads(data), (time.perf_counter() - t0) * 1000
    except socket.timeout:
        return None, float("inf")
    finally:
        s.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=["set", "recalibrate"])
    ap.add_argument("param", nargs="?")
    ap.add_argument("value", nargs="?", type=float)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5003)
    a = ap.parse_args()
    ack, ms = send(a.cmd, a.param, a.value, a.host, a.port)
    print(f"ack after {ms:.1f} ms: {ack}" if ack else "no ack within 500 ms")
    return 0 if ack and ack.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())

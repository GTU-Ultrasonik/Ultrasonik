"""Readable live view of the gateway in a terminal (for demos and checks).

Connects to the gateway like a browser (watch only, never takes control) and prints
  - every command, its ack and the marker on one line each, with the gateway time
  - once a second: state, mode, target, height, blower speed, ghost ball, module health

    python standins/watch.py                   # gateway on this computer, port 8080
    python standins/watch.py --url ws://192.168.137.1:8080/ws
    python standins/watch.py --raw             # also print every rig message (fast)
"""
from __future__ import annotations

import argparse
import asyncio
import json
import sys

import aiohttp


def fmt(v, unit="", digits=0):
    if v is None:
        return "—"
    return f"{v:.{digits}f}{unit}"


class View:
    def __init__(self, raw: bool):
        self.raw = raw
        self.latest: dict[str, dict] = {}
        self.health: dict = {}

    def line(self, rx: float, text: str) -> None:
        print(f"[{rx / 1000:8.2f} s] {text}", flush=True)

    def frame(self, f: dict) -> None:
        kind = f.get("ws")
        if kind == "hello":
            mode = "REPLAY" if f.get("replay") else "live"
            print(f"connected as client {f['client']} ({mode}, contract {f['contract']})", flush=True)
        elif kind == "data":
            for it in f["items"]:
                m = it["msg"]
                self.latest[m["type"]] = m
                if self.raw:
                    self.line(it["rx"], json.dumps(m, separators=(",", ":")))
        elif kind == "event":
            m = f["msg"]
            if m["type"] == "ack":
                ok = "OK " if m.get("ok") else "NO "
                extra = f" applied={m.get('applied')}" if "applied" in m else ""
                self.line(f["rx"], f"  ack    {m['src']}: {ok}{m.get('cmd')} {m.get('param') or ''} reason={m.get('reason')}{extra}")
            elif m["type"] == "marker":
                self.line(f["rx"], f"  MARKER {m['label']}  (module {m['module']})")
            elif m["type"] == "health":
                self.health = m["modules"]
        elif kind == "cmd_state":
            what = f.get("cmd")
            if what == "set":
                what = f"set {f.get('param')} = {f.get('value')}"
            elif what == "mode":
                what = f"mode {f.get('mode')}"
            state = f["state"].upper()
            reason = f" ({f['reason']})" if f.get("reason") and f["reason"] != "ok" else ""
            arrow = "->" if f["state"] == "pending" else "<-"
            print(f"{'':12} {arrow} command {what}: {state}{reason}", flush=True)
        elif kind == "control":
            c = f.get("controller")
            print(f"{'':12} control: {'nobody' if c is None else 'client ' + str(c)}", flush=True)

    def summary(self) -> None:
        st = self.latest.get("status", {})
        h = self.latest.get("height", {})
        mh = self.latest.get("model_height", {})
        mods = " ".join(f"{m.upper()}:{'on' if self.health.get(m, {}).get('online') else 'off'}"
                        for m in ("m2", "m3", "m4"))
        height = h.get("filt_mm") if h.get("filt_valid") else None
        print(f"{'':12} state={st.get('state', '—'):6} mode={st.get('mode', '—'):5} "
              f"target={fmt(st.get('target_mm'), ' mm'):>8} height={fmt(height, ' mm'):>8} "
              f"rpm={fmt(st.get('rpm')):>5} ghost={fmt(mh.get('h_mm'), ' mm'):>8} "
              f"fps={fmt(h.get('fps'), '', 0):>3}  {mods}", flush=True)


async def run(url: str, raw: bool, every: float) -> None:
    view = View(raw)
    while True:
        try:
            async with aiohttp.ClientSession() as s:
                async with s.ws_connect(url) as ws:
                    async def ticker():
                        while True:
                            await asyncio.sleep(every)
                            view.summary()
                    t = asyncio.create_task(ticker())
                    try:
                        async for msg in ws:
                            if msg.type == aiohttp.WSMsgType.TEXT:
                                view.frame(json.loads(msg.data))
                    finally:
                        t.cancel()
            print("gateway closed the connection; reconnecting…", flush=True)
        except aiohttp.ClientError:
            print("gateway not reachable; retrying…", flush=True)
        await asyncio.sleep(1)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--url", default="ws://127.0.0.1:8080/ws")
    ap.add_argument("--raw", action="store_true")
    ap.add_argument("--every", type=float, default=1.0, help="seconds between summary lines")
    args = ap.parse_args()
    for stream in (sys.stdout, sys.stderr):  # Windows consoles default to cp1252
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass
    try:
        asyncio.run(run(args.url, args.raw, args.every))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

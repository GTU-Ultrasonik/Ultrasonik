"""Stand-in for M5 / the M1 tool: receives M2's UDP height messages and logs them (CSV).

    python standins/udp_receiver.py --port 5010 --out reports/generated/udp_log.csv
"""
from __future__ import annotations

import argparse
import csv
import json
import socket
import time
from pathlib import Path

FIELDS = ["rx_s", "session", "seq", "frame", "capture_us", "raw_mm", "raw_valid", "filt_mm", "vel_mm_s",
          "filt_valid", "bridged", "fps", "reason"]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", type=int, default=5010)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--seconds", type=float, default=0.0, help="stop after this time (0 = until Ctrl+C)")
    a = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", a.port))
    s.settimeout(0.5)
    fh = open(a.out, "w", newline="", encoding="utf-8") if a.out else None
    w = csv.DictWriter(fh, FIELDS, extrasaction="ignore") if fh else None
    if w:
        w.writeheader()
    t0 = time.monotonic()
    n = 0
    try:
        while not a.seconds or time.monotonic() - t0 < a.seconds:
            try:
                data, _ = s.recvfrom(4096)
            except socket.timeout:
                continue
            d = json.loads(data)
            if d.get("type") != "height":
                continue
            n += 1
            d["rx_s"] = round(time.monotonic() - t0, 4)
            if w:
                w.writerow(d)
            if n % 60 == 0:
                print(f"{n} msgs  frame {d['frame']}  raw {d['raw_mm']}  filt {d['filt_mm']}  "
                      f"bridged {d['bridged']}  fps {d['fps']}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        if fh:
            fh.close()
    print(f"received {n} height messages")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

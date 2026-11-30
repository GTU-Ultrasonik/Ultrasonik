"""Stand-in for M3: reads M2's binary height frames from a serial port, checks them and logs them.

    python standins/serial_receiver.py --port COM7            # second port of a virtual pair / USB-UART loop
    python standins/serial_receiver.py --port /dev/ttyUSB1 --out reports/generated/serial_log.csv

Checks what M3 relies on: CRC, increasing sequence numbers within a session, a
new session after a restart, and the payload layout (PROVISIONAL, same as M3).
"""
from __future__ import annotations

import argparse
import csv
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from m2vision import contract  # noqa: E402


class HeightReceiver:
    """Decodes a byte stream into height records (also used by the tests over pyserial's loop://)."""

    def __init__(self) -> None:
        self.dec = contract.Decoder()
        self.session: int | None = None
        self.last_seq = -1
        self.old_or_repeated = 0
        self.sessions = 0
        self.records: list[dict] = []

    def feed(self, data: bytes) -> list[dict]:
        out = []
        for fr in self.dec.feed(data):
            if fr.type != contract.TYPE_HEIGHT or len(fr.payload) != contract.HEIGHT_LEN:
                continue
            if fr.session != self.session:
                self.session, self.last_seq = fr.session, fr.seq
                self.sessions += 1
            elif fr.seq <= self.last_seq:
                self.old_or_repeated += 1
                continue
            self.last_seq = fr.seq
            rec = contract.unpack_height(fr.payload)
            rec.update(session=fr.session, seq=fr.seq)
            out.append(rec)
        self.records += out
        return out


def main() -> int:
    import serial

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", required=True)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--seconds", type=float, default=0.0)
    a = ap.parse_args()
    ser = serial.serial_for_url(a.port, baudrate=a.baud, timeout=0.1)
    rx = HeightReceiver()
    t0 = time.monotonic()
    rows = []
    try:
        while not a.seconds or time.monotonic() - t0 < a.seconds:
            for r in rx.feed(ser.read(512)):
                r["rx_s"] = round(time.monotonic() - t0, 4)
                rows.append(r)
                if len(rows) % 60 == 0:
                    print(f"{len(rows)} frames  raw {r['raw_mm']} ({'ok' if r['raw_valid'] else 'invalid'})  "
                          f"filt {r['filt_mm']} ({'ok' if r['filt_valid'] else 'invalid'})  fps {r['fps']}  "
                          f"crc errors {rx.dec.crc_errors}", flush=True)
    except KeyboardInterrupt:
        pass
    ser.close()
    if a.out and rows:
        with open(a.out, "w", newline="", encoding="utf-8") as fh:
            w = csv.DictWriter(fh, list(rows[0]))
            w.writeheader()
            w.writerows(rows)
    print(f"frames {len(rows)}, CRC errors {rx.dec.crc_errors}, old/repeated {rx.old_or_repeated}, "
          f"sessions {rx.sessions}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

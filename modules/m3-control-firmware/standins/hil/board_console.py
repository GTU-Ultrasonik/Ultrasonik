"""Talks to the control board over UDP, as M5 would: shows its status, sends commands.

    python standins/hil/board_console.py                  # board IP learned from its status
    python standins/hil/board_console.py --board 192.168.137.50

The board sends status (30 Hz) to port 5010 (broadcast by default) and takes
commands on 5005. One status line is printed per second. Type a command and Enter:

    reset | start | stop | mode hold|wave|game | set <param> <value> | quit

Every command gets an ack with ok/refused and the reason. Useful for the first
board test (esp32_simball: the simulated ball flies after reset + start) and to
watch status.diag (lat_max_us, lat_over_5ms, heights_lost) during R3.3.
"""
from __future__ import annotations

import argparse
import json
import os
import queue
import socket
import sys
import threading
import time


def quiet_udp(sock) -> None:
    """Windows reports an ICMP 'port unreachable' from an earlier send as an error on the
    next recv (WSAECONNRESET), e.g. while the board is still booting. Turn that off."""
    if hasattr(socket, "SIO_UDP_CONNRESET"):
        sock.ioctl(socket.SIO_UDP_CONNRESET, False)


def read_commands(q: queue.Queue) -> None:
    for line in sys.stdin:
        q.put(line.strip())
    q.put("quit")


def to_command(line: str, session: int, rid: int) -> dict | None:
    parts = line.split()
    if not parts:
        return None
    msg = {"type": "command", "src": "m5", "session": session, "t": int(time.monotonic() * 1000),
           "request_id": rid, "cmd": parts[0]}
    if parts[0] == "mode" and len(parts) == 2:
        msg["mode"] = parts[1]
    elif parts[0] == "set" and len(parts) == 3:
        msg["param"] = parts[1]
        try:
            msg["value"] = float(parts[2])
        except ValueError:
            msg["value"] = parts[2]  # the board answers not_a_number
    elif parts[0] not in ("reset", "start", "stop"):
        print("commands: reset | start | stop | mode hold|wave|game | set <param> <value> | quit")
        return None
    return msg


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--board", help="board IP; default: learned from the first status")
    ap.add_argument("--board-port", type=int, default=5005)
    ap.add_argument("--listen", type=int, default=5010, help="status and ack port (the gateway's)")
    args = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", args.listen))
    sock.settimeout(0.05)
    quiet_udp(sock)
    board = args.board
    session = int.from_bytes(os.urandom(4), "little")
    rid = 0
    q: queue.Queue = queue.Queue()
    threading.Thread(target=read_commands, args=(q,), daemon=True).start()
    print(f"listening on UDP {args.listen}; waiting for the board's status ...")

    last_print, n_status, last = 0.0, 0, None
    t_start = time.monotonic()
    while True:
        try:
            data, (ip, _port) = sock.recvfrom(2048)
            m = json.loads(data)
            if m.get("type") == "status":
                n_status += 1
                last = m
                if board is None:
                    board = ip
                    print(f"board found at {ip}")
            elif m.get("type") == "ack":
                extra = f" applied={m['applied']}" if "applied" in m else ""
                print(f"  ack #{m.get('request_id')} {m.get('cmd')}: {'ok' if m.get('ok') else 'REFUSED'}"
                      f" ({m.get('reason')}){' pending' if m.get('pending') else ''}{extra}")
        except (socket.timeout, ConnectionResetError):
            pass
        except ValueError:
            print("  (malformed datagram ignored)")

        now = time.monotonic()
        if now - last_print >= 1.0:
            if last:
                d = last.get("diag", {})
                print(f"{last['state']:<6} fault={last['fault']:<14} h={last['h_used_mm']:>6} target={last['target_mm']:>6} "
                      f"rpm={last['rpm']:>4} m1={last['m1_state']} stuck={last['ball_stuck']} | {n_status}/s | "
                      f"lat_max_us={d.get('lat_max_us')} over5ms={d.get('lat_over_5ms')} lost={d.get('heights_lost')} "
                      f"heights={d.get('heights_used')} net_bad={d.get('net_bad')}")
            elif now - t_start > 5 and int(now - t_start) % 5 == 0:
                print("  no status yet: is the board on the same Wi-Fi, and is UDP 5010 allowed by the firewall?")
            last_print, n_status = now, 0

        try:
            line = q.get_nowait()
        except queue.Empty:
            continue
        if line in ("quit", "exit"):
            return
        if board is None:
            print("  board not found yet; wait for its status or pass --board")
            continue
        rid += 1
        msg = to_command(line, session, rid)
        if msg:
            sock.sendto(json.dumps(msg).encode(), (board, args.board_port))


if __name__ == "__main__":
    main()

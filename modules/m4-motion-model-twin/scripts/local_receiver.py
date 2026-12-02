"""Local receiver: plays the control board (M3) and logs the ``target_points`` it gets.

    python scripts/local_receiver.py [--config FILE] [--duration SECONDS] [--log FILE]

Every second it prints how many messages arrived, the largest gap and how far ahead the
targets reach. With ``--log`` every message is written to a file with its receive time
(``received_ns``, counted from the first message). Like the trajectory program it asks for a
higher priority, because it plays a real-time board: its own delays must not look like gaps
in the stream.
"""

from __future__ import annotations

import argparse
import json
import logging
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import configure_logging, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4 import wire  # noqa: E402
from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.priority import raise_priority  # noqa: E402
from ultrasonik_m4.standins import UdpRecorder, analyse_target_stream  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--duration", type=float, default=None)
    parser.add_argument("--log", type=Path, default=None, help="write every message to this file")
    parser.add_argument("--quiet", action="store_true", help="no line every second")
    parser.add_argument(
        "--normal-priority", action="store_true", help="do not ask for a higher priority"
    )
    arguments = parser.parse_args()
    configure_logging()
    if not arguments.normal_priority:
        raise_priority(logging.getLogger("m4.local_receiver"))
    net = load_config(arguments.config).network
    recorder = UdpRecorder(net.control_board_host, net.control_board_port)
    recorder.start()
    print(f"listening for target_points on {net.control_board_host}:{recorder.port}", flush=True)
    started = time.monotonic()
    shown = 0
    try:
        while arguments.duration is None or time.monotonic() - started < arguments.duration:
            time.sleep(1.0)
            if arguments.quiet:
                continue
            records = recorder.records()
            recent = records[shown:]
            shown = len(records)
            if not recent:
                print("no messages in the last second")
                continue
            stats = analyse_target_stream(recent)
            last = wire.target_points_from(wire.parse(recent[-1][1]))
            first_point, last_point = last.points[0], last.points[-1]
            print(
                f"{len(recent):3d} messages/s | largest gap {stats.largest_gap_ms:5.1f} ms | "
                f"reach {stats.shortest_reach_ms} ms | target {first_point.height_mm:7.2f} mm "
                f"-> {last_point.height_mm:7.2f} mm | "
                f"feed-forward {first_point.feed_forward_rpm:+d} rpm"
            )
    except KeyboardInterrupt:
        pass
    finally:
        recorder.stop()
    records = recorder.records()
    if arguments.log is not None:
        arguments.log.parent.mkdir(parents=True, exist_ok=True)
        with arguments.log.open("w", encoding="utf-8", newline="\n") as handle:
            for received_ns, datagram in records:
                try:
                    message = wire.parse(datagram)
                except wire.WireError:
                    continue
                message["received_ns"] = received_ns - records[0][0]
                handle.write(json.dumps(message, separators=(",", ":")) + "\n")
        print(f"wrote {len(records)} messages to {arguments.log}")
    if len(records) >= 2:
        stats = analyse_target_stream(records)
        print(
            f"total: {stats.messages} messages in {stats.duration_s:.1f} s, "
            f"{stats.mean_rate_hz:.2f} per second, largest gap {stats.largest_gap_ms:.1f} ms"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

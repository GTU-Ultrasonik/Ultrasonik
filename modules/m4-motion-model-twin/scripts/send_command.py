"""Test script that plays the gateway: sends one ``command`` and prints the ``ack``.

    python scripts/send_command.py PARAMETER VALUE [--config FILE]

Examples:
    python scripts/send_command.py mode sine
    python scripts/send_command.py centre 600
    python scripts/send_command.py frequency 0.2

Parameters: mode, centre, upper_amplitude, lower_amplitude, frequency, rise_fall_ratio,
top_assist. It listens on the gateway port of the configuration, so the real gateway
must not run at the same time.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.standins import CommandSender, UdpRecorder  # noqa: E402


def parse_value(text: str) -> object:
    try:
        return int(text)
    except ValueError:
        pass
    try:
        return float(text)
    except ValueError:
        return text


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__.splitlines()[0], formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("parameter")
    parser.add_argument("value")
    parser.add_argument("--config", type=Path, default=None)
    arguments = parser.parse_args()
    net = load_config(arguments.config).network
    with UdpRecorder(net.gateway_host, net.gateway_port) as acks:
        sender = CommandSender((net.trajectory_bind_host, net.trajectory_port), acks)
        try:
            ack = sender.send(arguments.parameter, parse_value(arguments.value))
        finally:
            sender.close()
    if ack is None:
        print("no ack within 500 ms (is the trajectory program running?)")
        return 2
    if ack.accepted:
        print(f"accepted: {arguments.parameter} = {ack.applied}")
        return 0
    print(f"refused: {ack.reason}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

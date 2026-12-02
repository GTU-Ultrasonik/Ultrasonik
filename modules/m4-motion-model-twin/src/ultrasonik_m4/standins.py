"""Stand-ins that replace the partner modules when M4 is tested alone.

- ``UdpRecorder``: listens on a UDP port and keeps every datagram with its receive time.
  As the *local receiver* it plays the control board (M3) and logs ``target_points``;
  on the gateway port it plays the gateway (M5) and logs ``ack`` and ``model_height``.
- ``CommandSender``: plays the gateway's command side: sends a ``command`` and waits for
  its ``ack``.
- ``StatusPlayer``: plays the control board's ``status`` output from a recorded or
  synthetic session, at the original timing.
- ``analyse_target_stream``: turns a recording of ``target_points`` into the numbers of
  requirement R4.4.
"""

from __future__ import annotations

import socket
import threading
import time
from collections.abc import Sequence
from dataclasses import dataclass
from typing import Any

import numpy as np

from . import wire

_NS_PER_S = 1_000_000_000


class UdpRecorder:
    """Records every datagram arriving on a UDP port, with its monotonic receive time."""

    def __init__(self, host: str = "127.0.0.1", port: int = 0) -> None:
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        self._socket.bind((host, port))
        self._socket.settimeout(0.05)
        self.host = host
        self.port: int = self._socket.getsockname()[1]
        self._records: list[tuple[int, bytes]] = []
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._loop, name="udp-recorder", daemon=True)

    def __enter__(self) -> UdpRecorder:
        self.start()
        return self

    def __exit__(self, *exc: object) -> None:
        self.stop()

    def start(self) -> None:
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread.is_alive():
            self._thread.join(timeout=2.0)
        self._socket.close()

    def _loop(self) -> None:
        while not self._stop.is_set():
            try:
                datagram, _ = self._socket.recvfrom(65535)
            except (TimeoutError, ConnectionResetError):
                continue
            except OSError:
                return
            received_ns = time.monotonic_ns()
            with self._lock:
                self._records.append((received_ns, datagram))

    def records(self) -> list[tuple[int, bytes]]:
        """All (receive time in ns, datagram) pairs so far."""
        with self._lock:
            return list(self._records)

    def messages(self, message_type: str | None = None) -> list[tuple[int, dict[str, Any]]]:
        """All valid messages so far, optionally of one type, with their receive times."""
        result = []
        for received_ns, datagram in self.records():
            try:
                message = wire.parse(datagram)
            except wire.WireError:
                continue
            if message_type is None or message[wire.KEY_TYPE] == message_type:
                result.append((received_ns, message))
        return result

    def clear(self) -> None:
        with self._lock:
            self._records.clear()


class CommandSender:
    """Sends ``command`` messages and waits for the matching ``ack`` on a recorder."""

    def __init__(
        self, target: tuple[str, int], acks: UdpRecorder, session: int = 0x5E55105
    ) -> None:
        self._target = target
        self._acks = acks
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._session = session
        self._start_ns = time.monotonic_ns()
        self._next_request = 1

    def close(self) -> None:
        self._socket.close()

    def send(self, parameter: str, value: Any, timeout_s: float = 0.5) -> wire.Ack | None:
        """Sends one command; returns its ack, or ``None`` when none arrives in time."""
        request_id = self._next_request
        self._next_request += 1
        t_ms = (time.monotonic_ns() - self._start_ns) // 1_000_000
        self._socket.sendto(
            wire.encode_command(self._session, t_ms, parameter, value, request_id), self._target
        )
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            for _, message in self._acks.messages(wire.TYPE_ACK):
                ack = wire.ack_from(message)
                if ack.request_id == request_id:
                    return ack
            time.sleep(0.002)
        return None

    def send_raw(self, datagram: bytes) -> None:
        self._socket.sendto(datagram, self._target)


class StatusPlayer:
    """Sends recorded ``status`` messages to the model program at their original timing."""

    def __init__(self, statuses: Sequence[tuple[int, dict[str, Any]]], target: tuple[str, int]):
        self._statuses = list(statuses)
        self._target = target

    def play(self, speed: float = 1.0) -> int:
        """Plays all messages; returns how many were sent. ``speed`` 2 plays twice as fast."""
        if not self._statuses:
            return 0
        sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        first_ms = self._statuses[0][0]
        start_ns = time.monotonic_ns()
        try:
            for received_ms, message in self._statuses:
                due_ns = start_ns + int((received_ms - first_ms) * 1_000_000 / speed)
                while True:
                    remaining_ns = due_ns - time.monotonic_ns()
                    if remaining_ns <= 0:
                        break
                    time.sleep(min(remaining_ns, 2_000_000) / _NS_PER_S)
                sender.sendto(wire.encode(message), self._target)
        finally:
            sender.close()
        return len(self._statuses)


@dataclass(frozen=True)
class StreamStatistics:
    """What a recording of ``target_points`` says about requirement R4.4."""

    messages: int
    duration_s: float
    mean_rate_hz: float
    lowest_second_count: int
    highest_second_count: int
    largest_gap_ms: float
    shortest_reach_ms: int
    longest_reach_ms: int
    sessions: int
    invalid: int
    # Diagnostics: how many arrival gaps exceed 40 ms, and the largest gap between the time
    # stamps of the sender (``t``), which shows whether a late arrival was sent late.
    gaps_above_40_ms: int = 0
    largest_send_gap_ms: float = 0.0


def analyse_target_stream(records: Sequence[tuple[int, bytes]]) -> StreamStatistics:
    """Computes rate, gaps and look-ahead of a recorded ``target_points`` stream.

    The rate is counted per whole second of the recording (first and last partial second
    left out), the gap is the time between two arrivals, and the reach is how far the last
    target of a message lies ahead of the message's own time stamp.
    """
    arrivals: list[int] = []
    sent_ms: list[int] = []
    reaches: list[int] = []
    sessions: set[int] = set()
    invalid = 0
    for received_ns, datagram in records:
        try:
            message = wire.target_points_from(wire.parse(datagram))
        except wire.WireError:
            invalid += 1
            continue
        arrivals.append(received_ns)
        sent_ms.append(message.header.t_ms)
        sessions.add(message.header.session)
        reaches.append(message.points[-1].t_ms - message.header.t_ms)
    if len(arrivals) < 2:
        return StreamStatistics(
            len(arrivals), 0.0, 0.0, 0, 0, float("inf"), 0, 0, len(sessions), invalid
        )
    times = (np.asarray(arrivals, dtype=np.int64) - arrivals[0]) / _NS_PER_S
    duration = float(times[-1])
    gaps_ms = np.diff(times) * 1000.0
    # Count per whole second. The seconds are placed so that arrivals fall in the middle
    # between two edges; a message exactly on an edge would otherwise flip between seconds.
    shifted = times + 0.5 * float(np.median(np.diff(times)))
    whole_seconds = int(np.floor(shifted[-1]))
    if whole_seconds >= 1:
        counts = np.histogram(shifted, bins=np.arange(0, whole_seconds + 1))[0]
        lowest, highest = int(counts.min()), int(counts.max())
    else:
        lowest = highest = len(arrivals)
    return StreamStatistics(
        messages=len(arrivals),
        duration_s=duration,
        mean_rate_hz=(len(arrivals) - 1) / duration if duration > 0 else 0.0,
        lowest_second_count=lowest,
        highest_second_count=highest,
        largest_gap_ms=float(gaps_ms.max()),
        shortest_reach_ms=min(reaches),
        longest_reach_ms=max(reaches),
        sessions=len(sessions),
        invalid=invalid,
        gaps_above_40_ms=int(np.count_nonzero(gaps_ms > 40.0)),
        largest_send_gap_ms=float(np.max(np.diff(np.asarray(sent_ms, dtype=np.int64)))),
    )

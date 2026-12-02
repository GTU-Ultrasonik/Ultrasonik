"""The two M4 programs that run on the computer during a session.

- ``TrajectoryProgram``: receives ``command``, answers with ``ack`` and sends
  ``target_points`` thirty times a second.
- ``ModelProgram``: receives ``status`` and sends ``model_height`` (the ghost ball).

Both use their own monotonic clock, counted in milliseconds from the moment they start,
pick a random session id at start and read every address and port from the configuration.
Neither a network error nor an unexpected error inside the generator or the predictor
stops them: it is logged and the loop carries on. A command that fails that way is refused
with the reason "internal error"; a target message that fails is skipped (the control board
keeps its last targets).
"""

from __future__ import annotations

import logging
import secrets
import socket
import threading
import time

from . import wire
from .config import M4Config
from .ghost import GhostPredictor
from .model_file import load_model_or_builtin
from .trajectory import Decision, TrajectoryGenerator

_NS_PER_MS = 1_000_000
_NS_PER_S = 1_000_000_000


def open_receiver(host: str, port: int) -> socket.socket:
    """Opens a non-blocking UDP socket bound to ``host:port`` (port 0 picks a free port)."""
    receiver = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    receiver.bind((host, port))
    receiver.setblocking(False)
    return receiver


def open_sender() -> socket.socket:
    return socket.socket(socket.AF_INET, socket.SOCK_DGRAM)


def new_session_id() -> int:
    """Random 32-bit session id from the operating system."""
    return secrets.randbits(32)


class _Sender:
    """Sends datagrams and reports a failing destination once instead of every time."""

    def __init__(self, logger: logging.Logger) -> None:
        self._socket = open_sender()
        self._logger = logger
        self._failing: set[tuple[str, int]] = set()

    def send(self, datagram: bytes, address: tuple[str, int]) -> None:
        try:
            self._socket.sendto(datagram, address)
        except OSError as error:
            if address not in self._failing:
                self._failing.add(address)
                self._logger.warning("cannot send to %s:%d: %s", address[0], address[1], error)
        else:
            self._failing.discard(address)

    def close(self) -> None:
        self._socket.close()


class TrajectoryProgram:
    """Trajectory generator with its UDP links."""

    def __init__(self, config: M4Config, logger: logging.Logger | None = None) -> None:
        self.config = config
        self.log = logger or logging.getLogger("m4.trajectory")
        self.model, self.model_file_found = load_model_or_builtin(
            config.model_parameter_file, self.log
        )
        self.generator = TrajectoryGenerator(config, self.model, start_time=0.0)
        self.session = new_session_id()
        net = config.network
        self._receiver = open_receiver(net.trajectory_bind_host, net.trajectory_port)
        self.port = self._receiver.getsockname()[1]
        self._sender = _Sender(self.log)
        self._control_board = (net.control_board_host, net.control_board_port)
        self._gateway = (net.gateway_host, net.gateway_port)
        timing = config.trajectory
        self._period_ns = round(_NS_PER_S / timing.send_rate_hz)
        self._offsets_ms = range(0, timing.horizon_ms + 1, timing.point_interval_ms)
        self.messages_sent = 0
        self.commands_accepted = 0
        self.commands_refused = 0
        self.datagrams_dropped = 0
        self.ticks_skipped = 0
        self.internal_errors = 0

    def run(self, stop: threading.Event | None = None, duration_s: float | None = None) -> None:
        """Runs until ``stop`` is set or ``duration_s`` has passed."""
        self.log.info(
            "trajectory program started: session %d, listening on port %d, targets to %s:%d",
            self.session,
            self.port,
            *self._control_board,
        )
        start_ns = time.monotonic_ns()
        end_ns = None if duration_s is None else start_ns + int(duration_s * _NS_PER_S)
        next_tick_ns = start_ns
        try:
            while not (stop is not None and stop.is_set()):
                now_ns = time.monotonic_ns()
                if end_ns is not None and now_ns >= end_ns:
                    break
                if now_ns >= next_tick_ns:
                    self._tick((now_ns - start_ns) // _NS_PER_MS)
                    next_tick_ns += self._period_ns
                    late_ns = time.monotonic_ns() - next_tick_ns
                    if late_ns > self._period_ns:
                        skipped = late_ns // self._period_ns
                        next_tick_ns += skipped * self._period_ns
                        self.ticks_skipped += int(skipped)
                    continue
                self._receive_commands((now_ns - start_ns) / _NS_PER_S)
                remaining_ns = next_tick_ns - time.monotonic_ns()
                if remaining_ns > 2 * _NS_PER_MS:
                    # Sleep in short pieces so commands are answered within a few milliseconds.
                    time.sleep(min(remaining_ns - 1_500_000, 4 * _NS_PER_MS) / _NS_PER_S)
                else:
                    time.sleep(0)
        finally:
            self.close()
            self.log.info(
                "trajectory program stopped: %d messages sent, %d commands accepted, %d refused",
                self.messages_sent,
                self.commands_accepted,
                self.commands_refused,
            )

    def close(self) -> None:
        self._receiver.close()
        self._sender.close()

    def _tick(self, t_ms: int) -> None:
        try:
            self._send_targets(t_ms)
        except Exception:
            self.internal_errors += 1
            self.log.exception("target message at %d ms failed; skipped", t_ms)

    def _send_targets(self, t_ms: int) -> None:
        generator = self.generator
        points = []
        for offset_ms in self._offsets_ms:
            point_ms = t_ms + offset_ms
            values = generator.point(point_ms / 1000.0)
            points.append(
                wire.TargetPoint(
                    point_ms, values.height_mm, values.feed_forward_rpm, values.assist_level
                )
            )
        self._sender.send(
            wire.encode_target_points(self.session, t_ms, points), self._control_board
        )
        self.messages_sent += 1
        if self.messages_sent % 64 == 0:
            generator.prune(t_ms / 1000.0 - 5.0)

    def _decide(self, now_s: float, command: wire.Command) -> Decision:
        try:
            return self.generator.request(now_s, command.parameter, command.value)
        except Exception as error:
            self.internal_errors += 1
            self.log.exception("command %s = %r failed", command.parameter, command.value)
            return Decision(False, None, f"internal error: {type(error).__name__}")

    def _receive_commands(self, now_s: float) -> None:
        while True:
            try:
                datagram, _ = self._receiver.recvfrom(wire.MAX_DATAGRAM_BYTES + 1)
            except BlockingIOError:
                return
            except ConnectionResetError:
                # Windows reports an unreachable destination of an earlier send here.
                continue
            except OSError as error:
                self.log.warning("receive failed: %s", error)
                return
            try:
                command = wire.command_from(wire.parse(datagram))
            except wire.WireError as error:
                self.datagrams_dropped += 1
                self.log.warning("dropped a datagram: %s", error)
                continue
            decision = self._decide(now_s, command)
            t_ms = int(now_s * 1000.0)
            self._sender.send(
                wire.encode_ack(
                    self.session,
                    t_ms,
                    command.request_id,
                    decision.accepted,
                    decision.applied,
                    decision.reason,
                ),
                self._gateway,
            )
            if decision.accepted:
                self.commands_accepted += 1
                self.log.info("accepted %s = %r", command.parameter, decision.applied)
            else:
                self.commands_refused += 1
                self.log.info(
                    "refused %s = %r: %s", command.parameter, command.value, decision.reason
                )


class ModelProgram:
    """Ghost-ball predictor with its UDP links."""

    def __init__(self, config: M4Config, logger: logging.Logger | None = None) -> None:
        self.config = config
        self.log = logger or logging.getLogger("m4.model")
        self.model, self.model_file_found = load_model_or_builtin(
            config.model_parameter_file, self.log
        )
        self.predictor: GhostPredictor | None = None
        if self.model_file_found:
            self.predictor = GhostPredictor(self.model, config.ghost, config.rig)
        else:
            self.log.warning("no ghost ball is sent without a model parameter file")
        self.session = new_session_id()
        net = config.network
        self._receiver = open_receiver(net.model_bind_host, net.model_port)
        self._receiver.setblocking(True)
        self._receiver.settimeout(0.05)
        self.port = self._receiver.getsockname()[1]
        self._sender = _Sender(self.log)
        self._gateway = (net.gateway_host, net.gateway_port)
        self.statuses_received = 0
        self.heights_sent = 0
        self.datagrams_dropped = 0
        self.internal_errors = 0

    def run(self, stop: threading.Event | None = None, duration_s: float | None = None) -> None:
        """Runs until ``stop`` is set or ``duration_s`` has passed."""
        self.log.info(
            "model program started: session %d, listening on port %d, heights to %s:%d",
            self.session,
            self.port,
            *self._gateway,
        )
        start_ns = time.monotonic_ns()
        end_ns = None if duration_s is None else start_ns + int(duration_s * _NS_PER_S)
        try:
            while not (stop is not None and stop.is_set()):
                if end_ns is not None and time.monotonic_ns() >= end_ns:
                    break
                try:
                    datagram, _ = self._receiver.recvfrom(wire.MAX_DATAGRAM_BYTES + 1)
                except (TimeoutError, BlockingIOError, ConnectionResetError):
                    continue
                except OSError as error:
                    self.log.warning("receive failed: %s", error)
                    continue
                self._handle(datagram, (time.monotonic_ns() - start_ns) // _NS_PER_MS)
        finally:
            self.close()
            self.log.info(
                "model program stopped: %d status messages, %d heights sent",
                self.statuses_received,
                self.heights_sent,
            )

    def close(self) -> None:
        self._receiver.close()
        self._sender.close()

    def _handle(self, datagram: bytes, t_ms: int) -> None:
        try:
            status = wire.status_from(wire.parse(datagram))
        except wire.WireError as error:
            self.datagrams_dropped += 1
            self.log.warning("dropped a datagram: %s", error)
            return
        self.statuses_received += 1
        if self.predictor is None:
            return
        try:
            height = self.predictor.update(status)
        except Exception:
            # A status that breaks the prediction is skipped; the next one is used.
            self.internal_errors += 1
            self.log.exception("ghost-ball prediction failed; status skipped")
            return
        if height is not None:
            self._sender.send(wire.encode_model_height(self.session, t_ms, height), self._gateway)
            self.heights_sent += 1

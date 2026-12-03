"""The M2 program: from a frame to one height message (Section 5.3, Figure 9).

VisionCore is the hardware-free processing, used the same way by the tests
(frame by frame, synthetic clock) and by the running program:

    measure(frame)  -> mark check (start, every minute, on request), frame rate,
                       detection, calibration, plausibility -> raw height
    estimate(meas)  -> Kalman estimator -> one HeightMsg; an estimator error is
                       caught: filtered invalid, the raw height keeps flowing

VisionApp runs it with threads: a grabber that keeps only the newest frame, a
detection thread (measure), an estimation-and-sending thread (estimate, serial
frame to M3, UDP JSON to M5 and the M1 tool), and a command thread (UDP, one
ack per command).
"""
from __future__ import annotations

import queue
import socket
import threading
import time
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from . import contract
from .calibration import Calibration, CalibrationError, fit, marks_moved
from .capture import Frame, Grabber, LatestSlot, Source
from .config import resolve
from .detect import BallDetector, detect_marks
from .estimator import Estimate, FpsMeter, HeightEstimator, Plausibility


@dataclass
class Measurement:
    frame_no: int
    t_s: float
    raw_mm: float
    raw_valid: bool
    reason: str
    fps: float
    trusted: bool          # calibration and frame rate are fine (otherwise all data is invalid)
    col: float = float("nan")
    proc_ms: float = 0.0


class VisionCore:
    def __init__(self, cfg: dict, calibration: Calibration | None = None, save_calibration: bool = False):
        self.cfg = cfg
        g, d, c = cfg["geometry"], cfg["detection"], cfg["checks"]
        self.g, self.c = g, c
        self.detector = BallDetector(tuple(g["ball_strip"]), d["threshold"], d["open_kernel_px"],
                                     d["area_min_ratio"], d["area_max_ratio"], d["circularity_min"])
        self.mark_threshold = d["mark_threshold"]
        self.plaus = Plausibility(g["tube_min_mm"], g["tube_max_mm"], c["jump_limit_mm"], c["reacquire_frames"])
        self.fps_meter = FpsMeter(c["fps_window_s"], c["fps_min_span_s"])
        self.est = HeightEstimator.from_config(cfg["estimator"])
        self.save_path = resolve(cfg["calibration_file"]) if save_calibration else None
        self.cal = calibration
        self.cal_ok = False
        self.camera_moved = False
        self.last_mark_dev = float("nan")
        self.next_check_t: float | None = None
        self.lock = threading.Lock()
        self.recal_evt: threading.Event | None = None
        self.last_cal_result: tuple[bool, str] = (False, "not calibrated yet")
        self.pending_params: dict[str, float] = {}
        self.params = {"threshold": float(d["threshold"]), "filter_strength": float(cfg["estimator"]["filter_strength"])}
        self.stats: Counter = Counter()
        self.estimator_errors = 0
        # fault-injection point for the tests (T2.7): changes a raw reading before the checks
        self.raw_hook: Callable[[int, float], float] | None = None
        if calibration is not None:
            self._use_calibration(calibration)
            self.cal_ok = False      # still checked against the marks on the first frame

    # ---- live settings (called from the command thread)

    def set_param(self, name: str, value: float) -> float:
        applied = float(int(round(value))) if contract.PARAM_LIMITS[name][2] else float(value)
        with self.lock:
            self.pending_params[name] = applied
            self.params[name] = applied
        return applied

    def request_recalibration(self) -> threading.Event:
        evt = threading.Event()
        with self.lock:
            self.recal_evt = evt
        return evt

    def _apply_pending(self) -> None:
        with self.lock:
            p, self.pending_params = self.pending_params, {}
        if "threshold" in p:
            self.detector.threshold = int(p["threshold"])
        if "filter_strength" in p:
            self.est.set_strength(p["filter_strength"])

    # ---- calibration and the mark check

    def _use_calibration(self, cal: Calibration) -> None:
        self.cal = cal
        mid = 0.5 * (self.g["ball_strip"][2] + self.g["ball_strip"][3])
        self.detector.expected_diameter_px = self.g["ball_diameter_mm"] * cal.ball_px_per_mm(mid)

    def _calibrate(self, image) -> tuple[bool, str]:
        cols = detect_marks(image, tuple(self.g["mark_band"]), self.mark_threshold)
        try:
            cal = fit(cols, self.g["mark_heights_mm"], self.g["principal_col"], self.g["marks_distance_mm"],
                      self.g["ball_behind_marks_mm"], self.g["calibration_degree"])
        except CalibrationError as e:
            self.cal_ok = False
            return False, str(e)
        self._use_calibration(cal)
        self.cal_ok, self.camera_moved = True, False
        self.plaus.reset()
        self.est.reset()
        if self.save_path is not None:
            cal.save(self.save_path)
        return True, f"ok, residual {cal.residual_mm:.2f} mm"

    def _mark_check(self, image) -> None:
        with self.lock:
            evt, self.recal_evt = self.recal_evt, None
        if evt is not None or self.cal is None:
            self.last_cal_result = self._calibrate(image)
            self.stats["calibrations"] += 1
            if evt is not None:
                evt.set()
            return
        cols = detect_marks(image, tuple(self.g["mark_band"]), self.mark_threshold)
        moved, dev = marks_moved(self.cal, cols, self.c["mark_tolerance_px"])
        self.last_mark_dev = dev
        self.stats["mark_checks"] += 1
        if moved:
            self.camera_moved = True           # latched until a new calibration
        self.cal_ok = not self.camera_moved

    # ---- per frame

    def measure(self, f: Frame) -> Measurement:
        t0 = time.perf_counter()
        self._apply_pending()
        due = self.next_check_t is None or f.t_s >= self.next_check_t
        if due or self.recal_evt is not None:
            self._mark_check(f.image)
            if due:
                self.next_check_t = f.t_s + self.c["mark_check_interval_s"]
        fps = self.fps_meter.update(f.t_s)
        det = self.detector.detect(f.image)
        raw = self.cal.to_height(det.col) if (det.valid and self.cal is not None) else float("nan")
        if self.raw_hook is not None and det.valid:
            raw = self.raw_hook(f.frame_no, raw)
        if not self.cal_ok:
            reason = "camera moved" if self.camera_moved else "not calibrated"
        elif fps < self.c["fps_floor"]:
            reason = "low frame rate"
        elif not det.valid:
            reason = det.reason
        else:
            ok, reason = self.plaus.check(f.frame_no, raw)
            reason = "" if ok else reason
        trusted = self.cal_ok and fps >= self.c["fps_floor"]
        valid = reason == ""
        self.stats["frames"] += 1
        if not valid:
            self.stats[f"invalid: {reason}"] += 1
        return Measurement(f.frame_no, f.t_s, raw, valid, reason, fps, trusted, det.col,
                           (time.perf_counter() - t0) * 1000.0)

    def estimate(self, m: Measurement) -> contract.HeightMsg:
        try:
            e = self.est.step(m.frame_no, m.t_s, m.raw_mm if m.raw_valid else None)
        except Exception:  # noqa: BLE001 - R2.12: an estimator failure never stops the raw height
            self.estimator_errors += 1
            self.est.reset()
            e = Estimate()
        filt_ok = e.valid and m.trusted
        return contract.HeightMsg(m.frame_no, int(round(m.t_s * 1e6)), m.raw_mm, m.raw_valid,
                                  e.h_mm, e.v_mm_s, filt_ok, e.bridged and filt_ok, m.fps, m.reason)

    def process(self, f: Frame) -> contract.HeightMsg:
        return self.estimate(self.measure(f))


# ---------------------------------------------------------------- outputs

class SerialOut:
    """Binary height frames to M3 (115200 8N1).

    A frame is 33 bytes (about 2.9 ms on the wire); at 60 fps the link is under a
    fifth full. If M3 stops reading and the buffer fills, a write gives up after
    10 ms and the frame is counted as dropped: M2 never stalls on its output.
    """

    def __init__(self, port: str, baud: int = 115200, write_timeout_s: float = 0.010):
        import serial

        self.ser = serial.serial_for_url(port, baudrate=baud, timeout=0, write_timeout=write_timeout_s)
        self.dropped = 0

    def send(self, data: bytes) -> None:
        try:
            self.ser.write(data)
        except Exception:  # noqa: BLE001 - serial timeouts and unplugged adapters must not stop M2
            self.dropped += 1

    def close(self) -> None:
        self.ser.close()


class UdpOut:
    def __init__(self, targets: list[tuple[str, int]]):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.targets = [(h, int(p)) for h, p in targets]
        self.errors = 0

    def send(self, data: bytes) -> None:
        for t in self.targets:
            try:
                self.sock.sendto(data, t)
            except OSError:
                self.errors += 1

    def close(self) -> None:
        self.sock.close()


# ---------------------------------------------------------------- the running program

class VisionApp:
    def __init__(self, cfg: dict, source: Source, core: VisionCore | None = None,
                 serial_out: SerialOut | None = None, udp_out: UdpOut | None = None,
                 command_port: int | None = None, on_message: Callable | None = None):
        self.cfg = cfg
        self.core = core or VisionCore(cfg)
        self.source = source
        self.serial_out, self.udp_out = serial_out, udp_out
        self.command_port = command_port
        self.on_message = on_message
        self.session = contract.new_session_id()
        self.seq = 0
        self.t0 = time.monotonic()
        self.slot = LatestSlot()
        self.q: queue.Queue = queue.Queue(maxsize=8)
        self.stop_evt = threading.Event()
        self.done = threading.Event()
        self.threads: list[threading.Thread] = []
        self.acks: dict[tuple[int, int], bytes] = {}
        self.cmd_sock: socket.socket | None = None
        self.bound_command_port: int | None = None

    def t_ms(self) -> int:
        return int((time.monotonic() - self.t0) * 1000)

    def start(self) -> "VisionApp":
        self.grabber = Grabber(self.source, self.slot)
        self.threads = [self.grabber,
                        threading.Thread(target=self._detect_loop, name="m2-detect", daemon=True),
                        threading.Thread(target=self._estimate_loop, name="m2-estimate", daemon=True)]
        if self.command_port is not None:
            self.cmd_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.cmd_sock.bind((self.cfg["outputs"].get("command_bind", "0.0.0.0"), self.command_port))
            self.cmd_sock.settimeout(0.1)
            self.bound_command_port = self.cmd_sock.getsockname()[1]
            self.threads.append(threading.Thread(target=self._command_loop, name="m2-command", daemon=True))
        for t in self.threads:
            t.start()
        return self

    def _detect_loop(self) -> None:
        while not self.stop_evt.is_set():
            f = self.slot.take(timeout=0.2)
            if f is None:
                if self.slot.closed:
                    break
                continue
            m = self.core.measure(f)
            try:
                self.q.put_nowait((m, f))
            except queue.Full:           # estimation is far faster; never block detection
                self.core.stats["queue_full"] += 1
        self.q.put(None)

    def _estimate_loop(self) -> None:
        try:
            while True:
                item = self.q.get()
                if item is None:
                    break
                m, f = item
                msg = self.core.estimate(m)
                self.seq += 1
                if self.serial_out:
                    self.serial_out.send(msg.frame(self.session, self.seq))
                if self.udp_out:
                    self.udp_out.send(msg.json(self.session, self.t_ms(), self.seq))
                if self.on_message:
                    self.on_message(msg, m, f)
        finally:
            self.done.set()

    def _command_loop(self) -> None:
        while not self.stop_evt.is_set():
            try:
                data, addr = self.cmd_sock.recvfrom(2048)
            except socket.timeout:
                continue
            except OSError:
                break
            self.cmd_sock.sendto(self.handle_command(data), addr)

    def handle_command(self, data: bytes) -> bytes:
        cmd = contract.parse_command(data)
        key = (cmd.session, cmd.request_id)
        if cmd.request_id >= 0 and key in self.acks:     # repeated request: same answer, not applied twice
            return self.acks[key]
        if cmd.error:
            ack = contract.ack_json(cmd, self.session, self.t_ms(), False, None, cmd.error)
        elif cmd.cmd == "set":
            applied = self.core.set_param(cmd.param, cmd.value)
            ack = contract.ack_json(cmd, self.session, self.t_ms(), True, applied)
        else:  # recalibrate: done on the next frame by the detection thread
            evt = self.core.request_recalibration()
            if evt.wait(0.15):
                ok, reason = self.core.last_cal_result
            else:
                ok, reason = False, "no frame within 150 ms"
            ack = contract.ack_json(cmd, self.session, self.t_ms(), ok, None, reason)
        if cmd.request_id >= 0:
            self.acks[key] = ack
        return ack

    def wait(self, timeout: float | None = None) -> bool:
        return self.done.wait(timeout)

    def stop(self) -> None:
        self.stop_evt.set()
        self.grabber.stop()
        self.slot.close()
        for t in self.threads:
            t.join(timeout=1.0)
        if self.cmd_sock:
            self.cmd_sock.close()
        self.source.close()
        for out in (self.serial_out, self.udp_out):
            if out:
                out.close()


def load_calibration(cfg: dict) -> Calibration | None:
    p: Path = resolve(cfg["calibration_file"])
    try:
        return Calibration.load(p) if p.exists() else None
    except (ValueError, TypeError, KeyError):
        return None

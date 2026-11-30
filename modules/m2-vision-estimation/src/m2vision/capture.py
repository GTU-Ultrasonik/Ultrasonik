"""Frame sources and the newest-frame-only capture (Section 5.3, Camera).

Cameras and drivers can queue several old frames; if processing falls behind
for a moment the program would then work on frames 50-80 ms old. The grabber
thread therefore reads frames continuously and keeps only the newest one in a
one-place slot; the detection thread always takes the newest frame, and frames
it never took are counted as skipped. Where the backend supports it, the camera
buffer is set to one frame.

Every frame carries its capture time (monotonic clock, seconds) and a frame
number counted by the grabber, so the age of the data is always known.
"""
from __future__ import annotations

import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Optional, Protocol

import numpy as np


@dataclass
class Frame:
    image: np.ndarray
    frame_no: int
    t_s: float                       # capture time, seconds on the camera clock (monotonic)
    truth_mm: float | None = None    # synthetic sources only
    seen_mm: float | None = None
    arrived_s: float = 0.0           # monotonic time the grabber handed it over (frame age)


class Source(Protocol):
    def read(self) -> Optional[Frame]: ...   # blocks until the next frame; None at the end
    def close(self) -> None: ...


# ---------------------------------------------------------------- sources

_BACKENDS = {"MSMF": "CAP_MSMF", "DSHOW": "CAP_DSHOW", "V4L2": "CAP_V4L2", "AVFOUNDATION": "CAP_AVFOUNDATION",
             "ANY": "CAP_ANY"}
_PROPS = [("buffer_size", "CAP_PROP_BUFFERSIZE"), ("auto_exposure", "CAP_PROP_AUTO_EXPOSURE"),
          ("exposure", "CAP_PROP_EXPOSURE"), ("gain", "CAP_PROP_GAIN"), ("auto_white_balance", "CAP_PROP_AUTO_WB"),
          ("white_balance", "CAP_PROP_WB_TEMPERATURE"), ("autofocus", "CAP_PROP_AUTOFOCUS"),
          ("focus", "CAP_PROP_FOCUS")]


class CameraSource:
    """A UVC camera through OpenCV with the per-system backend and profile (Section 2.7)."""

    def __init__(self, index: int, width: int, height: int, fps: float, profile: dict):
        import cv2

        self.cv2 = cv2
        self.cap = None
        self.applied: dict[str, object] = {}
        for name in profile.get("backends", ["ANY"]):
            api = getattr(cv2, _BACKENDS.get(name, "CAP_ANY"), cv2.CAP_ANY)
            cap = cv2.VideoCapture(index, api)
            if cap.isOpened():
                self.cap, self.backend = cap, name
                break
            cap.release()
        if self.cap is None:
            raise RuntimeError(f"camera {index} could not be opened with {profile.get('backends')}")
        if profile.get("fourcc"):
            self.cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*profile["fourcc"]))
        self.cap.set(cv2.CAP_PROP_FRAME_WIDTH, width)
        self.cap.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
        self.cap.set(cv2.CAP_PROP_FPS, fps)
        for key, prop in _PROPS:
            v = profile.get(key)
            if v is not None:
                ok = self.cap.set(getattr(cv2, prop), float(v))
                self.applied[key] = (v, bool(ok), self.cap.get(getattr(cv2, prop)))
        self.n = 0
        self.t0 = time.monotonic()

    def read(self) -> Optional[Frame]:
        ok, img = self.cap.read()
        t = time.monotonic() - self.t0
        if not ok:
            return None
        self.n += 1
        return Frame(img, self.n, t)

    def close(self) -> None:
        self.cap.release()


class VideoFileSource:
    """A recorded or synthetic video file, played at its own frame rate (or as fast as possible)."""

    def __init__(self, path: Path, realtime: bool = True, loop: bool = False):
        import cv2

        self.cap = cv2.VideoCapture(str(path))
        if not self.cap.isOpened():
            raise RuntimeError(f"cannot open video {path}")
        self.fps = self.cap.get(cv2.CAP_PROP_FPS) or 60.0
        self.realtime, self.loop = realtime, loop
        self.n = 0
        self.t0 = time.monotonic()
        self.cv2 = cv2

    def read(self) -> Optional[Frame]:
        ok, img = self.cap.read()
        if not ok and self.loop:
            self.cap.set(self.cv2.CAP_PROP_POS_FRAMES, 0)
            ok, img = self.cap.read()
        if not ok:
            return None
        t = self.n / self.fps
        self.n += 1
        if self.realtime:
            _sleep_until(self.t0 + t)
        return Frame(img, self.n, t)

    def close(self) -> None:
        self.cap.release()


class SyntheticSource:
    """Synthetic frames with ground truth, paced in real time (or as fast as possible)."""

    def __init__(self, scenario, realtime: bool = True, loop: bool = False):
        from . import synth

        self.synth, self.sc = synth, scenario
        self.realtime, self.loop = realtime, loop
        self.it = synth.frames(scenario)
        self.offset_s = 0.0
        self.t0 = time.monotonic()
        self.n = 0

    def read(self) -> Optional[Frame]:
        f = next(self.it, None)
        if f is None and self.loop:
            self.offset_s += self.sc.duration_s
            self.it = self.synth.frames(self.sc)
            f = next(self.it, None)
        if f is None:
            return None
        t = f.t_s + self.offset_s
        if self.realtime:
            _sleep_until(self.t0 + t)
        self.n += 1
        return Frame(f.image, self.n, t, f.truth_mm, f.seen_mm)

    def close(self) -> None:
        pass


def _sleep_until(t_mono: float) -> None:
    while True:
        d = t_mono - time.monotonic()
        if d <= 0:
            return
        time.sleep(d if d > 0.002 else 0.0005)


# ---------------------------------------------------------------- newest frame only

class LatestSlot:
    """One-place mailbox: put() replaces the frame, take() waits for a frame newer than the last taken."""

    def __init__(self) -> None:
        self.cond = threading.Condition()
        self.frame: Optional[Frame] = None
        self.taken_no = 0
        self.put_count = 0
        self.skipped = 0
        self.closed = False

    def put(self, f: Frame) -> None:
        f.arrived_s = time.monotonic()
        with self.cond:
            if self.frame is not None and self.frame.frame_no > self.taken_no:
                self.skipped += 1          # never processed: a newer frame replaces it
            self.frame = f
            self.put_count += 1
            self.cond.notify_all()

    def newest_no(self) -> int:
        with self.cond:
            return self.frame.frame_no if self.frame else 0

    def take(self, timeout: float | None = None) -> Optional[Frame]:
        with self.cond:
            ok = self.cond.wait_for(lambda: self.closed or (self.frame is not None and
                                                            self.frame.frame_no > self.taken_no), timeout)
            if not ok or self.frame is None or self.frame.frame_no <= self.taken_no:
                return None
            self.taken_no = self.frame.frame_no
            return self.frame

    def close(self) -> None:
        with self.cond:
            self.closed = True
            self.cond.notify_all()


class Grabber(threading.Thread):
    """Reads the source continuously and keeps only the newest frame."""

    def __init__(self, source: Source, slot: LatestSlot, on_end: Callable[[], None] | None = None):
        super().__init__(name="m2-grabber", daemon=True)
        self.source, self.slot, self.on_end = source, slot, on_end
        self.stop_evt = threading.Event()

    def run(self) -> None:
        try:
            while not self.stop_evt.is_set():
                f = self.source.read()
                if f is None:
                    break
                self.slot.put(f)
        finally:
            self.slot.close()
            if self.on_end:
                self.on_end()

    def stop(self) -> None:
        self.stop_evt.set()

"""Synthetic videos with a known ball position in every frame (Section 5.3).

The generator draws what the rig camera sees, turned 90 degrees: the tube as a
horizontal strip (left = bottom grille, 0 mm), the calibration marks every
100 mm and the white ball, through a pinhole camera. Because the ball centre is
23 mm further from the camera than the marks, it is drawn with that parallax,
so the calibration's parallax correction is really tested.

Disturbances: sensor noise, MJPG compression, motion blur over the exposure, a glare streak and
spot on the acrylic, LED display flicker (coloured LEDs and a brightness
ripple), frames without a usable ball (dropped), a camera that is moved, a
lower frame rate, capture-time jitter and a known camera delay (the frame shows
the ball as it was `delay_s` before its capture time).

Ground truth per frame: `truth_mm` (ball height at the capture time, what M2
should output after delay compensation) and `seen_mm` (height in the image).
"""
from __future__ import annotations

import argparse
import csv
import math
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterator

import numpy as np


# ---------------------------------------------------------------- trajectories

def traj_hold(h: float = 500.0) -> Callable[[float], float]:
    return lambda t: h


def traj_wave(center=500.0, amp=150.0, freq=0.5) -> Callable[[float], float]:
    return lambda t: center + amp * math.sin(2 * math.pi * freq * t)


def traj_step(h0=300.0, h1=500.0, t0=3.0, wn=2.5, zeta=0.6) -> Callable[[float], float]:
    """A ball moved by the controller: damped second-order response, not a jump."""
    wd = wn * math.sqrt(1 - zeta * zeta)

    def f(t: float) -> float:
        if t < t0:
            return h0
        s = t - t0
        e = math.exp(-zeta * wn * s) * (math.cos(wd * s) + zeta / math.sqrt(1 - zeta * zeta) * math.sin(wd * s))
        return h0 + (h1 - h0) * (1 - e)
    return f


TRAJECTORIES = {"hold": traj_hold, "wave": traj_wave, "step": traj_step,
                "slow": lambda: traj_wave(500.0, 50.0, 0.1)}


# ---------------------------------------------------------------- scene

@dataclass
class Camera:
    """Pinhole model of the rig camera (Section 3): 0.8 m from the tube, turned 90 degrees."""
    width: int = 640
    height: int = 480
    f_px: float = 460.0                 # focal length in pixels (about 70 degrees across)
    cx: float = 320.0                   # principal column
    axis_mm: float = 500.0              # height seen on the optical axis
    marks_dist_mm: float = 800.0        # camera to the tube's front surface (marks)
    ball_behind_mm: float = 23.0        # ball centre behind the marks
    row_mm: float = 240.0               # image row of the tube axis

    def col_of_mark(self, h_mm: float) -> float:
        return self.cx + self.f_px * (h_mm - self.axis_mm) / self.marks_dist_mm

    def col_of_ball(self, h_mm: float) -> float:
        return self.cx + self.f_px * (h_mm - self.axis_mm) / (self.marks_dist_mm + self.ball_behind_mm)

    def ball_radius_px(self, d_mm: float = 40.0) -> float:
        return 0.5 * d_mm * self.f_px / (self.marks_dist_mm + self.ball_behind_mm)


@dataclass
class Scenario:
    name: str = "hold"
    traj: Callable[[float], float] = field(default_factory=traj_hold)
    duration_s: float = 10.0
    fps: float = 60.0
    seed: int = 1
    noise_sigma: float = 6.0            # grey levels
    exposure_s: float = 0.004           # motion blur
    delay_s: float = 0.030              # camera delay: image shows the ball this long before capture
    jitter_s: float = 0.0005            # capture-time jitter (std)
    glare: bool = False
    flicker: bool = False
    drops: list[tuple[int, int]] = field(default_factory=list)   # (first frame, count) without a ball
    no_ball: bool = False
    shift_px: tuple[float, float] = (0.0, 0.0)                   # camera moved by (dx, dy) ...
    shift_from_s: float = 0.0                                    # ... from this time on
    ball_level: float = 235.0
    jpeg_quality: int | None = 85        # UVC cameras send MJPG: compression artefacts (None = off)
    camera: Camera = field(default_factory=Camera)


@dataclass
class SynthFrame:
    image: np.ndarray        # BGR uint8
    frame_no: int
    t_s: float               # capture time (camera clock)
    truth_mm: float          # ball height at the capture time
    seen_mm: float           # ball height shown in the image (t - delay)
    has_ball: bool


def _disc_patch(cx: float, cy: float, r: float, x0: int, y0: int, w: int, h: int) -> np.ndarray:
    """Anti-aliased disc coverage (0..1) on a patch whose top-left is (x0, y0)."""
    ys, xs = np.mgrid[y0:y0 + h, x0:x0 + w]
    d = np.sqrt((xs - cx) ** 2 + (ys - cy) ** 2)
    return np.clip(r + 0.5 - d, 0.0, 1.0)


class Renderer:
    def __init__(self, sc: Scenario):
        self.sc = sc
        cam = sc.camera
        rng = np.random.default_rng(sc.seed)
        self.rng = rng
        # noise bank: cheap per-frame noise with the right statistics
        self.noise = [rng.normal(0.0, sc.noise_sigma, (cam.height, cam.width, 1)).astype(np.float32)
                      for _ in range(8)]
        self.base = self._background()

    def _background(self) -> np.ndarray:
        cam = self.sc.camera
        img = np.full((cam.height, cam.width, 3), 14.0, np.float32)
        r0, r1 = int(cam.row_mm - 13), int(cam.row_mm + 13)          # tube inner (46 mm) ~ 26 px
        img[r0:r1, 10:630] = 26.0
        img[r0 - 2:r0, 10:630] = 55.0                                 # tube walls
        img[r1:r1 + 2, 10:630] = 55.0
        img[r0 - 30:r0 - 24, 10:630] = 20.0                           # column behind the marks
        self.r0, self.r1 = r0, r1
        if self.sc.glare:
            img[r0 + 1:r0 + 3, 380:470] = 250.0                       # thin streak along the tube
            cv = _disc_patch(220.0, r1 - 4.0, 3.0, 210, r1 - 12, 20, 16)  # small glare spot
            img[r1 - 12:r1 + 4, 210:230] += (cv * 220.0)[:, :, None]
        return img

    def _marks(self, img: np.ndarray, dx: float, dy: float) -> None:
        cam = self.sc.camera
        y0, y1 = int(round(cam.row_mm - 34 + dy)), int(round(cam.row_mm - 22 + dy))
        cols = np.arange(cam.width, dtype=np.float32)
        for h in range(0, 1001, 100):
            u = cam.col_of_mark(h) + dx
            cover = np.clip(1.5 + 0.5 - np.abs(cols - u), 0.0, 1.0)    # 3 px wide, anti-aliased
            m = cover > 0
            yellow = np.array([40.0, 220.0, 230.0], np.float32)
            img[y0:y1, m] = img[y0:y1, m] * (1 - cover[m, None]) + yellow * cover[m, None]

    def render(self, t: float, frame_no: int, seen_fn: Callable[[float], float], has_ball: bool,
               dx: float, dy: float) -> np.ndarray:
        sc, cam = self.sc, self.sc.camera
        img = self.base.copy()
        self._marks(img, dx, dy)
        if has_ball:
            r = cam.ball_radius_px()
            cy = cam.row_mm + dy
            # motion blur: average the ball over the exposure (centre of exposure = seen time)
            k = 5
            ts = [t - sc.exposure_s / 2 + sc.exposure_s * (i + 0.5) / k for i in range(k)]
            us = [cam.col_of_ball(seen_fn(tt)) + dx for tt in ts]
            x0 = int(math.floor(min(us) - r - 2))
            x1 = int(math.ceil(max(us) + r + 3))
            y0, y1 = int(math.floor(cy - r - 2)), int(math.ceil(cy + r + 3))
            x0c, x1c = max(0, x0), min(cam.width, x1)
            if x1c > x0c:
                cover = np.zeros((y1 - y0, x1c - x0c), np.float32)
                for u in us:
                    cover += _disc_patch(u, cy, r, x0c, y0, x1c - x0c, y1 - y0)
                cover /= k
                # simple shading: slightly darker rim, like a lit sphere
                patch = img[y0:y1, x0c:x1c]
                patch[:] = patch * (1 - cover[:, :, None]) + sc.ball_level * cover[:, :, None]
        if sc.flicker:
            gain = 1.0 + 0.12 * math.sin(2 * math.pi * 7.0 * t)          # display ripple (aliased PWM)
            img *= gain
            on = (frame_no // 3) % 2 == 0
            for i, x in enumerate(range(60, 600, 45)):                     # LED display next to the tube
                col = (30.0, 30.0, 255.0) if i % 2 else (40.0, 255.0, 40.0)
                if on ^ (i % 3 == 0):
                    img[self.r1 + 8:self.r1 + 14, x:x + 8] = col
                    img[self.r1 + 2:self.r1 + 5, x:x + 8] = col            # reflection on the tube
        img += self.noise[frame_no % len(self.noise)]
        out = np.clip(img, 0, 255).astype(np.uint8)
        if sc.jpeg_quality:
            import cv2
            ok, buf = cv2.imencode(".jpg", out, [cv2.IMWRITE_JPEG_QUALITY, int(sc.jpeg_quality)])
            if ok:
                out = cv2.imdecode(buf, cv2.IMREAD_COLOR)
        return out


def frames(sc: Scenario) -> Iterator[SynthFrame]:
    """All frames of a scenario, in order, with their ground truth."""
    r = Renderer(sc)
    dropped = set()
    for first, n in sc.drops:
        dropped.update(range(first, first + n))
    n_frames = int(round(sc.duration_s * sc.fps))
    for i in range(n_frames):
        t = i / sc.fps + (r.rng.normal(0.0, sc.jitter_s) if sc.jitter_s and i else 0.0)
        seen_fn = lambda tt: sc.traj(tt - sc.delay_s)  # noqa: E731 - closure over sc
        has_ball = not sc.no_ball and i not in dropped
        moved = t >= sc.shift_from_s
        dx, dy = sc.shift_px if moved else (0.0, 0.0)
        img = r.render(t, i, seen_fn, has_ball, dx, dy)
        yield SynthFrame(img, i, t, sc.traj(t), sc.traj(t - sc.delay_s), has_ball)


def make(name: str, **kw) -> Scenario:
    """Named scenario with its trajectory, e.g. make("wave", glare=True)."""
    traj = kw.pop("traj", None) or TRAJECTORIES[name]()
    return Scenario(name=name, traj=traj, **kw)


def from_spec(spec: str, duration_s: float = 60.0) -> Scenario:
    """Scenario from a command-line spec, so the input can be changed at the demo:

        wave,glare,flicker              named trajectory + disturbances
        hold,h=700                      ball held at 700 mm
        wave,h=400,amp=250,freq=1       centre, amplitude (mm), frequency (Hz)
        step,from=200,to=800,at=2       step 200 -> 800 mm at t = 2 s
        hold,drop=3:0.5                 no ball from t = 3 s for 0.5 s (gap); repeatable
        hold,noball                     no ball at all
        wave,move=4                     camera moved 8 px at t = 4 s
        wave,fps=45 / noise=15 / delay=60   lower frame rate, sensor noise, camera delay (ms)
    """
    name, *opts = (spec or "wave").split(",")
    if name not in TRAJECTORIES:
        raise ValueError(f"unknown scenario {name!r} (choose from {', '.join(sorted(TRAJECTORIES))})")
    flags, vals = set(), {}
    for o in opts:
        k, eq, v = o.partition("=")
        (vals.setdefault(k, []).append(v) if eq else flags.add(k))
    unknown = (flags - {"glare", "flicker", "noball"}) | (
        set(vals) - {"h", "amp", "freq", "from", "to", "at", "drop", "move", "fps", "noise", "delay"})
    if unknown:
        raise ValueError(f"unknown option(s) {sorted(unknown)} in {spec!r}")

    def num(k, default):
        return float(vals[k][-1]) if k in vals else default

    if name == "hold":
        traj = traj_hold(num("h", 500.0))
    elif name == "wave":
        traj = traj_wave(num("h", 500.0), num("amp", 150.0), num("freq", 0.5))
    elif name == "step":
        traj = traj_step(num("from", 300.0), num("to", num("h", 500.0)), num("at", 3.0))
    else:
        traj = traj_wave(num("h", 500.0), num("amp", 50.0), num("freq", 0.1))
    fps = num("fps", 60.0)
    kw = dict(name=name, traj=traj, duration_s=duration_s, fps=fps, glare="glare" in flags,
              flicker="flicker" in flags, no_ball="noball" in flags,
              noise_sigma=num("noise", 6.0), delay_s=num("delay", 30.0) / 1000.0)
    drops = []
    for d in vals.get("drop", []):
        t0, _, dur = d.partition(":")
        drops.append((int(round(float(t0) * fps)), max(1, int(round(float(dur or 0.1) * fps)))))
    kw["drops"] = drops
    if "move" in vals:
        kw.update(shift_px=(8.0, 0.0), shift_from_s=num("move", 0.0))
    return Scenario(**kw)


# ---------------------------------------------------------------- CLI: write a video + truth CSV

def main(argv: list[str] | None = None) -> int:
    import cv2

    ap = argparse.ArgumentParser(description="Write a synthetic M2 video (AVI, MJPG) and its ground truth (CSV).")
    ap.add_argument("scenario", choices=sorted(TRAJECTORIES))
    ap.add_argument("--out", type=Path, default=Path("fixtures/videos"))
    ap.add_argument("--duration", type=float, default=10.0)
    ap.add_argument("--fps", type=float, default=60.0)
    ap.add_argument("--glare", action="store_true")
    ap.add_argument("--flicker", action="store_true")
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args(argv)
    sc = make(a.scenario, duration_s=a.duration, fps=a.fps, glare=a.glare, flicker=a.flicker, seed=a.seed)
    a.out.mkdir(parents=True, exist_ok=True)
    stem = f"{a.scenario}{'_glare' if a.glare else ''}{'_flicker' if a.flicker else ''}_{int(a.fps)}fps"
    vw = cv2.VideoWriter(str(a.out / f"{stem}.avi"), cv2.VideoWriter_fourcc(*"MJPG"), a.fps,
                         (sc.camera.width, sc.camera.height))
    with open(a.out / f"{stem}.csv", "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(["frame", "t_s", "truth_mm", "seen_mm", "has_ball"])
        for f in frames(sc):
            vw.write(f.image)
            w.writerow([f.frame_no, f"{f.t_s:.6f}", f"{f.truth_mm:.3f}", f"{f.seen_mm:.3f}", int(f.has_ball)])
    vw.release()
    print(f"wrote {a.out / stem}.avi and .csv")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
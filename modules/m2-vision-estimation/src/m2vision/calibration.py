"""Pixel-to-height calibration (Section 5.3, Calibration).

The marks on the tube's front surface (every 100 mm) give the pixel-to-height
curve, fitted as a low-order polynomial (handles mild lens distortion). The
ball's centre is 23 mm further from the camera than the marks, so it looks
slightly closer to the optical axis; one constant factor corrects this:

    h_ball(u) = h_axis + (h_marks(u) - h_axis) * (D + d) / D

with D the camera-to-marks distance, d = 23 mm, and h_axis the height seen on
the optical axis (principal column). The marks are checked at start and once a
minute: if they moved by more than the tolerance, the camera has moved and only
invalid data is sent until a new calibration.
"""
from __future__ import annotations

import json
from dataclasses import asdict, dataclass
from pathlib import Path

import numpy as np


@dataclass
class Calibration:
    coeffs: list[float]            # h_marks(u) = polyval(coeffs, u)
    mark_cols: list[float]         # where the marks were, for the movement check
    mark_heights_mm: list[float]
    principal_col: float
    parallax_factor: float
    residual_mm: float             # RMS fit residual on the marks

    def marks_mm(self, col: float) -> float:
        return float(np.polyval(self.coeffs, col))

    def to_height(self, col: float) -> float:
        h_axis = self.marks_mm(self.principal_col)
        return h_axis + (self.marks_mm(col) - h_axis) * self.parallax_factor

    def ball_px_per_mm(self, col: float) -> float:
        d = np.polyder(np.poly1d(self.coeffs))(col)              # mm per px at the marks
        return 1.0 / (abs(float(d)) * self.parallax_factor)

    def save(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(asdict(self), indent=2), encoding="utf-8")

    @staticmethod
    def load(path: Path) -> "Calibration":
        return Calibration(**json.loads(Path(path).read_text(encoding="utf-8")))


class CalibrationError(Exception):
    pass


def fit(mark_cols: np.ndarray, mark_heights_mm: list[float], principal_col: float, marks_distance_mm: float,
        ball_behind_mm: float, degree: int = 2) -> Calibration:
    cols = np.sort(np.asarray(mark_cols, dtype=np.float64))
    if len(cols) != len(mark_heights_mm):
        raise CalibrationError(f"found {len(cols)} marks, expected {len(mark_heights_mm)}")
    if np.any(np.diff(cols) < 5):
        raise CalibrationError("marks too close together")
    hs = np.asarray(mark_heights_mm, dtype=np.float64)
    coeffs = np.polyfit(cols, hs, degree)
    res = float(np.sqrt(np.mean((np.polyval(coeffs, cols) - hs) ** 2)))
    if res > 3.0:
        raise CalibrationError(f"mark fit residual {res:.1f} mm too large")
    return Calibration(list(map(float, coeffs)), list(map(float, cols)), list(map(float, hs)),
                       float(principal_col), (marks_distance_mm + ball_behind_mm) / marks_distance_mm, res)


def marks_moved(cal: Calibration, found_cols: np.ndarray, tol_px: float) -> tuple[bool, float]:
    """True if the marks are not where the calibration saw them (camera moved, or marks hidden)."""
    found = np.sort(np.asarray(found_cols, dtype=np.float64))
    if len(found) != len(cal.mark_cols):
        return True, float("inf")
    dev = float(np.max(np.abs(found - np.asarray(cal.mark_cols))))
    return dev > tol_px, dev

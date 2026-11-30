"""Ball and mark detection (Section 5.3, Detection).

Only a narrow strip around the tube is processed. The ball is white on black:
"whiteness" is the smallest of the three colour channels, so coloured LEDs and
their reflections (bright in one channel only) never look like the ball. The
strip is thresholded, cleaned with a small opening (removes thin glare streaks
and specks), and the contour that fits a ball of the expected size gives a
sub-pixel centre from intensity-weighted image moments. No clear ball, or more
than one candidate, gives an invalid frame.
"""
from __future__ import annotations

import math
from dataclasses import dataclass

import cv2
import numpy as np


@dataclass
class Detection:
    valid: bool
    col: float = float("nan")      # ball centre, full-image column (sub-pixel)
    row: float = float("nan")
    diameter_px: float = float("nan")
    candidates: int = 0
    reason: str = ""


class BallDetector:
    def __init__(self, strip: tuple[int, int, int, int], threshold: int = 170, open_kernel_px: int = 5,
                 area_min_ratio: float = 0.5, area_max_ratio: float = 1.6, circularity_min: float = 0.6):
        self.y0, self.y1, self.x0, self.x1 = strip
        self.threshold = int(threshold)
        k = max(1, int(open_kernel_px))
        self.kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k))
        self.area_min_ratio = area_min_ratio
        self.area_max_ratio = area_max_ratio
        self.circularity_min = circularity_min
        self.expected_diameter_px = 22.0

    def detect(self, image: np.ndarray) -> Detection:
        roi = image[self.y0:self.y1, self.x0:self.x1]
        white = roi.min(axis=2) if roi.ndim == 3 else roi
        _, mask = cv2.threshold(white, self.threshold, 255, cv2.THRESH_BINARY)
        mask = cv2.morphologyEx(mask, cv2.MORPH_OPEN, self.kernel)
        contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
        exp_area = math.pi * (self.expected_diameter_px / 2) ** 2
        good = []
        for c in contours:
            area = cv2.contourArea(c)
            if not (self.area_min_ratio * exp_area <= area <= self.area_max_ratio * exp_area):
                continue
            perim = cv2.arcLength(c, True)
            circ = 4 * math.pi * area / (perim * perim) if perim > 0 else 0.0
            x, y, w, h = cv2.boundingRect(c)
            aspect = w / h if h else 0.0
            # a moving ball is blurred along the tube, so allow a longer shape that way
            if circ < self.circularity_min or not (0.6 <= aspect <= 2.0):
                continue
            good.append((c, x, y, w, h))
        if not good:
            return Detection(False, candidates=0, reason="no ball")
        if len(good) > 1:
            return Detection(False, candidates=len(good), reason="ambiguous")
        c, x, y, w, h = good[0]
        blob = np.zeros((h + 2, w + 2), np.uint8)
        cv2.drawContours(blob, [c], -1, 255, thickness=-1, offset=(-x + 1, -y + 1))
        sub = white[max(0, y - 1):y + h + 1, max(0, x - 1):x + w + 1].astype(np.float32)
        blob = blob[:sub.shape[0], :sub.shape[1]]
        weights = np.where(blob > 0, np.maximum(sub - self.threshold * 0.5, 0.0), 0.0)
        m = cv2.moments(weights, binaryImage=False)
        if m["m00"] <= 0:
            return Detection(False, candidates=1, reason="empty blob")
        cx = m["m10"] / m["m00"] + max(0, x - 1) + self.x0
        cy = m["m01"] / m["m00"] + max(0, y - 1) + self.y0
        return Detection(True, cx, cy, float(h), 1)


def detect_marks(image: np.ndarray, band: tuple[int, int, int, int], threshold: int = 120) -> np.ndarray:
    """Sub-pixel columns of the calibration marks in the mark band, left to right."""
    y0, y1, x0, x1 = band
    roi = image[y0:y1, x0:x1]
    grey = cv2.cvtColor(roi, cv2.COLOR_BGR2GRAY) if roi.ndim == 3 else roi
    prof = grey.astype(np.float32).mean(axis=0)
    on = prof > threshold
    cols = []
    i, n = 0, len(prof)
    while i < n:
        if on[i]:
            j = i
            while j < n and on[j]:
                j += 1
            lo, hi = max(0, i - 1), min(n, j + 1)          # include the anti-aliased edges
            w = np.maximum(prof[lo:hi] - prof.min(), 0.0)
            if w.sum() > 0 and (j - i) <= 12:            # a mark is a few pixels wide
                cols.append(float((np.arange(lo, hi) * w).sum() / w.sum()) + x0)
            i = j
        else:
            i += 1
    return np.array(cols, dtype=np.float64)

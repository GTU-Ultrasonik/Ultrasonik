"""M2 - vision and height estimation (Ultrasonik, CSE396).

From camera frames to one height message per frame: detection, calibration,
plausibility, a two-state Kalman estimator with gap bridging and delay
compensation, and the serial/UDP outputs. See the module README.
"""

__version__ = "0.1.0"

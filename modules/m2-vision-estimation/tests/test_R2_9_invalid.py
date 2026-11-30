"""R2.9 / T2.9: a moved camera, no ball or a low frame rate gives invalid data.

Pass: always invalid (raw and filtered). The camera is checked against the marks
at start and periodically (once a minute on the rig; every 0.5 s in this test).
"""
import numpy as np
import pytest

from helpers import cfg, run
from m2vision import synth
from m2vision.capture import Frame
from m2vision.pipeline import VisionCore


def _calibration_from_rig():
    """Calibration made before the camera was knocked: first frame of an undisturbed video."""
    core = VisionCore(cfg())
    f = next(synth.frames(synth.make("hold", duration_s=0.1)))
    core.measure(Frame(f.image, f.frame_no, f.t_s))
    assert core.cal_ok
    return core.cal


@pytest.mark.parametrize("shift", [(6.0, 0.0), (-4.0, 0.0), (3.0, 2.0)])
def test_R2_9_camera_moved_before_start_always_invalid(shift, record):
    cal = _calibration_from_rig()
    r = run(synth.make("wave", duration_s=4.0, shift_px=shift), core=VisionCore(cfg(), calibration=cal))
    valid = int(r.raw_valid.sum() + r.filt_valid.sum())
    ok = record("R2.9", f"valid outputs, camera moved by {shift} px before start", valid, 0, "==", "frames")
    assert ok and all(x == "camera moved" for x in r.reasons)


def test_R2_9_same_camera_position_is_accepted(record):
    cal = _calibration_from_rig()
    r = run(synth.make("wave", duration_s=3.0), core=VisionCore(cfg(), calibration=cal))
    share = 100.0 * float(np.mean(r.raw_valid[r.after(0.5)]))
    ok = record("R2.9", "valid raw with the calibrated camera in place (control)", share, 99.0, ">=", "%")
    assert ok


def test_R2_9_camera_moved_while_running_detected_at_next_check(record):
    settings = cfg(checks={"mark_check_interval_s": 0.5})
    r = run(synth.make("wave", duration_s=6.0, shift_px=(6.0, 0.0), shift_from_s=3.2), settings)
    moved = r.t >= 3.2
    first_invalid = r.t[moved & ~r.raw_valid][0]
    after = r.t >= first_invalid
    ok1 = record("R2.9", "valid outputs after the move was detected", int(r.raw_valid[after].sum() +
                 r.filt_valid[after].sum()), 0, "==", "frames")
    ok2 = record("R2.9", "move detected after (check interval 0.5 s in this test)", (first_invalid - 3.2) * 1000,
                 500.0 + 17.0, "<=", "ms")
    assert ok1 and ok2


def test_R2_9_no_ball_always_invalid(record):
    r = run(synth.make("hold", duration_s=4.0, no_ball=True))
    ok = record("R2.9", "valid outputs without a ball", int(r.raw_valid.sum() + r.filt_valid.sum()), 0, "==", "frames")
    assert ok


@pytest.mark.parametrize("fps", [30.0, 45.0, 52.0])
def test_R2_9_low_frame_rate_always_invalid(fps, record):
    r = run(synth.make("wave", duration_s=4.0, fps=fps))
    ok = record("R2.9", f"valid outputs at {fps:g} fps (floor 55 fps)", int(r.raw_valid.sum() + r.filt_valid.sum()),
                0, "==", "frames")
    assert ok and all(x == "low frame rate" for x in r.reasons[1:])

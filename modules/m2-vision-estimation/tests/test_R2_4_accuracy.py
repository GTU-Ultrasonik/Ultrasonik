"""R2.4 / T2.4: heights are accurate on a moving ball.

Synthetic wave (+-150 mm, 0.5 Hz) and step (300 -> 500 mm, controller-like
response) videos with sensor noise, MJPG compression, motion blur and a 30 ms
camera delay. Pass: filtered error below 5 mm RMS against the true height at
the capture time.
"""
import pytest

from helpers import rms, run
from m2vision import synth


@pytest.mark.parametrize("name", ["wave", "step"])
def test_R2_4_filtered_error_on_moving_ball(name, record, save_series):
    r = run(synth.make(name, duration_s=12.0, seed=11))
    sel = r.after(1.0) & r.filt_valid
    err = r.filt[sel] - r.truth[sel]
    save_series(f"R2_4_{name}", t=r.t, truth=r.truth, raw=r.raw, filt=r.filt, bridged=r.bridged)
    ok = record("R2.4", f"filtered error RMS, {name}", rms(err), 5.0, "<", "mm RMS")
    record("R2.4", f"frames with a valid filtered height, {name} (after 1 s)", 100 * sel.sum() / r.after(1.0).sum(),
           95.0, ">=", "%")
    assert ok, rms(err)
    assert sel.sum() >= 0.95 * r.after(1.0).sum()

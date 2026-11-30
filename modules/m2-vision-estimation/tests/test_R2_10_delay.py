"""R2.10 / T2.10: the camera delay is compensated.

Synthetic sine +-15 cm at 0.5 Hz; the image shows the ball 40 ms before its
capture time (the camera delay measured on the rig). Pass: filtered lag behind
the true height below 15 ms. The same run without compensation is recorded for
comparison.
"""
import numpy as np

from helpers import cfg, run
from m2vision import synth

DELAY_MS = 40.0


def lag_ms(r, traj) -> float:
    sel = r.after(1.0) & r.filt_valid
    lags = np.arange(-80.0, 80.0, 0.25)
    cost = [np.mean((r.filt[sel] - np.array([traj(t - L / 1000) for t in r.t[sel]])) ** 2) for L in lags]
    return float(lags[int(np.argmin(cost))])


def test_R2_10_filtered_lag_with_known_delay(record, save_series):
    traj = synth.traj_wave(500.0, 150.0, 0.5)
    sc = synth.make("wave", traj=traj, duration_s=10.0, delay_s=DELAY_MS / 1000, seed=4)
    r = run(sc, cfg(estimator={"camera_delay_ms": DELAY_MS}))
    r0 = run(sc, cfg(estimator={"camera_delay_ms": 0.0}))
    lag, lag0 = lag_ms(r, traj), lag_ms(r0, traj)
    save_series("R2_10_delay", t=r.t, truth=r.truth, raw=r.raw, filt=r.filt, filt_uncomp=r0.filt)
    record("R2.10", "lag without delay compensation (reference)", abs(lag0), DELAY_MS + 10, "<=", "ms",
           note="shows what is compensated")
    ok = record("R2.10", "filtered lag with compensation, 40 ms camera delay", abs(lag), 15.0, "<", "ms")
    assert ok, (lag, lag0)
    assert abs(lag0) > 25.0          # the test really contains a delay

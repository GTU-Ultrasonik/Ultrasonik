"""R2.5 / T2.5: the filtered height is much smoother than the raw one.

Still ball, extra sensor noise (12 grey levels), 10 s. Pass: filtered spread
(standard deviation) below half of the raw spread, at the default filter strength.
"""
import numpy as np

from helpers import run
from m2vision import synth


def test_R2_5_filtered_spread_below_half_of_raw(record, save_series):
    r = run(synth.make("hold", duration_s=10.0, noise_sigma=12.0, seed=5))
    sel = r.after(1.0) & r.filt_valid & r.raw_valid
    raw_sd, filt_sd = float(np.std(r.raw[sel])), float(np.std(r.filt[sel]))
    save_series("R2_5_still", t=r.t, truth=r.truth, raw=r.raw, filt=r.filt)
    record("R2.5", "raw spread (std), still ball", raw_sd, 10.0, "<", "mm", note="reference")
    ok = record("R2.5", "filtered spread / raw spread", filt_sd / raw_sd, 0.5, "<", "")
    assert ok, (raw_sd, filt_sd)

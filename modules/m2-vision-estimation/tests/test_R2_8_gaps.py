"""R2.8 / T2.8: short gaps are bridged; long gaps are reported.

1 to 20 frames without a usable ball are dropped at known places in a still,
a slow (+-50 mm, 0.1 Hz) and a wave (+-150 mm, 0.5 Hz) video at 60 fps.
Pass: gaps up to 5 frames and 80 ms are bridged and flagged, never marked as
real; bridged error below 5 mm (still, slow) and 15 mm (wave); longer gaps give
invalid data within 100 ms of the last real measurement.
"""
import numpy as np
import pytest

from helpers import run
from m2vision import synth

GAPS = list(range(1, 21))
LIMIT = {"hold": 5.0, "slow": 5.0, "wave": 15.0}


@pytest.mark.parametrize("name", ["hold", "slow", "wave"])
def test_R2_8_gaps_bridged_or_reported(name, record, save_series):
    fps = 60.0
    starts = [int(fps * (1.5 + 1.2 * i)) for i in range(len(GAPS))]
    sc = synth.make(name, duration_s=1.5 + 1.2 * len(GAPS) + 1.0, fps=fps, seed=8,
                    drops=list(zip(starts, GAPS)))
    r = run(sc)
    dropped = ~r.has_ball
    worst_err, worst_invalid_ms, max_bridged = 0.0, 0.0, 0
    for s, n in zip(starts, GAPS):
        gap = np.arange(s, s + n)
        assert not r.raw_valid[gap].any(), "a dropped frame was marked as a real measurement"
        last_real_t = r.t[s - 1]
        br = gap[r.bridged[gap]]
        max_bridged = max(max_bridged, len(br))
        if br.size:
            worst_err = max(worst_err, float(np.max(np.abs(r.filt[br] - r.truth[br]))))
            assert np.all(r.t[br] - last_real_t <= 0.080 + 1e-9) and len(br) <= 5
        short = n <= 5 and (n * (1 / fps)) <= 0.080
        if short:
            assert r.bridged[gap].all() and r.filt_valid[gap].all(), f"gap of {n} not bridged"
        else:
            first_invalid = gap[~r.filt_valid[gap]][0]
            worst_invalid_ms = max(worst_invalid_ms, (r.t[first_invalid] - last_real_t) * 1000)
            assert not r.filt_valid[gap[gap >= first_invalid]].any()
    save_series(f"R2_8_{name}", t=r.t, truth=r.truth, raw=r.raw, filt=r.filt, bridged=r.bridged, dropped=dropped)
    ok1 = record("R2.8", f"bridged error, max, {name}", worst_err, LIMIT[name], "<", "mm")
    ok2 = record("R2.8", f"long gap -> invalid after the last real measurement, {name}", worst_invalid_ms,
                 100.0, "<=", "ms")
    ok3 = record("R2.8", f"most bridged frames in one gap, {name}", max_bridged, 5, "<=", "frames")
    assert ok1 and ok2 and ok3, (worst_err, worst_invalid_ms, max_bridged)

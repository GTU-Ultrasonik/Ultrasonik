"""R2.7 / T2.7: physically impossible readings are always rejected.

200 readings are replaced before the checks: 150 jumps of 10 cm (up or down)
and 50 readings outside the tube, spread over a hold and a wave video.
Pass: all rejected; the filtered height is undisturbed (compared with the same
video without injections).
"""
import numpy as np
import pytest

from helpers import rms, run
from m2vision import synth


@pytest.mark.parametrize("name", ["hold", "wave"])
def test_R2_7_impossible_readings_rejected(name, record, save_series):
    sc = synth.make(name, duration_s=22.0, seed=21)
    clean = run(sc)
    injected = {}
    frames = range(70, 70 + 200 * 6, 6)                  # one injection every 6th frame
    for i, n in enumerate(frames):
        injected[n] = ("outside", -40.0 if i % 2 else 1080.0) if i % 4 == 0 else ("jump", 100.0 if i % 2 else -100.0)

    def hook(frame_no, h):
        kind, v = injected.get(frame_no, (None, 0.0))
        return h + v if kind == "jump" else (v if kind == "outside" else h)

    r = run(sc, raw_hook=hook)
    idx = np.array(sorted(injected))
    accepted = int(np.sum(r.raw_valid[idx]))
    both = clean.filt_valid & r.filt_valid
    dev = np.abs(r.filt[both] - clean.filt[both])
    save_series(f"R2_7_{name}", t=r.t, truth=r.truth, raw=r.raw, filt=r.filt, clean=clean.filt)
    ok1 = record("R2.7", f"injected readings accepted, {name} (200 injected)", accepted, 0, "==", "readings")
    ok2 = record("R2.7", f"filtered deviation from the clean run, max, {name}", float(dev.max()), 3.0, "<", "mm")
    sel = r.after(1.0) & r.filt_valid
    ok3 = record("R2.7", f"filtered error RMS with injections, {name}", rms(r.filt[sel] - r.truth[sel]), 5.0, "<", "mm")
    assert len(idx) == 200 and ok1 and ok2 and ok3
    assert r.filt_valid[r.after(1.0)].mean() > 0.99            # still flying on the filtered height

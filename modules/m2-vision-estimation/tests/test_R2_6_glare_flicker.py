"""R2.6 / T2.6: detection is robust to light, glare and the LED display.

Synthetic videos with a glare streak and spot on the tube, a flickering LED
display with reflections, and a brightness ripple; the ball crosses the glare.
Pass: invalid frames below 5 %; no wrong valid reading (raw more than 10 mm off).
"""
import numpy as np
import pytest

from helpers import run
from m2vision import synth


@pytest.mark.parametrize("name", ["wave", "step", "hold_on_spot"])
def test_R2_6_glare_and_flicker(name, record, save_series):
    if name == "hold_on_spot":
        sc = synth.make("hold", traj=synth.traj_hold(321.0), duration_s=8.0, glare=True, flicker=True, seed=3)
    else:
        sc = synth.make(name, duration_s=10.0, glare=True, flicker=True, seed=3)
    r = run(sc)
    sel = r.after(0.5)
    invalid = 100.0 * float(np.mean(~r.raw_valid[sel]))
    wrong = int(np.sum(np.abs(r.raw[sel & r.raw_valid] - r.seen[sel & r.raw_valid]) > 10.0))
    save_series(f"R2_6_{name}", t=r.t, truth=r.seen, raw=r.raw, filt=r.filt)
    ok1 = record("R2.6", f"invalid frames, {name} with glare and flicker", invalid, 5.0, "<", "%")
    ok2 = record("R2.6", f"wrong valid readings (> 10 mm), {name}", wrong, 0, "==", "frames")
    assert ok1 and ok2, (invalid, wrong)

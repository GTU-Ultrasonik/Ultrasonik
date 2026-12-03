"""R2.11 / T2.11: settings change live and are confirmed.

The program runs with its threads on a real-time synthetic video and listens
for UDP commands; the stand-in M5 sends them. Pass: value applied, ack returned
within 200 ms; bad values refused with a reason and nothing changed; a repeated
request is answered again but not applied twice.
"""
import time

import pytest

from command_sender import send
from helpers import cfg
from m2vision import synth
from m2vision.capture import SyntheticSource
from m2vision.pipeline import VisionApp


@pytest.fixture
def app():
    settings = cfg(outputs={"command_bind": "127.0.0.1"})
    a = VisionApp(settings, SyntheticSource(synth.make("wave", duration_s=60.0), realtime=True),
                  command_port=0).start()
    time.sleep(0.5)
    yield a
    a.stop()


def _wait(cond, timeout=0.5):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if cond():
            return True
        time.sleep(0.005)
    return False


def test_R2_11_set_commands_applied_and_acked(app, record):
    port = app.bound_command_port
    worst = 0.0
    for param, value, check in [
        ("threshold", 160, lambda: app.core.detector.threshold == 160),
        ("filter_strength", 0.3, lambda: abs(app.core.est.strength - 0.3) < 1e-9),
        ("filter_strength", 1.0, lambda: abs(app.core.est.strength - 1.0) < 1e-9),
        ("threshold", 175.4, lambda: app.core.detector.threshold == 175),
    ]:
        ack, ms = send("set", param, value, port=port)
        worst = max(worst, ms)
        assert ack and ack["ok"] and ack["param"] == param and ack["src"] == "m2", ack
        assert _wait(check), f"{param} not applied"
    ok = record("R2.11", "ack time, worst of the set commands", worst, 200.0, "<=", "ms")
    assert ok


def test_R2_11_recalibrate_acked(app, record):
    ack, ms = send("recalibrate", port=app.bound_command_port)
    ok = record("R2.11", "ack time, recalibrate", ms, 200.0, "<=", "ms")
    assert ack and ack["ok"], ack
    assert ok


@pytest.mark.parametrize("param,value,reason", [
    ("threshold", 999, "out of range"), ("filter_strength", -0.1, "out of range"),
    ("filter_strength", "high", "not a number"), ("exposure", 3, "unknown parameter")])
def test_R2_11_bad_values_refused_nothing_changes(app, param, value, reason):
    before = dict(app.core.params)
    ack, ms = send("set", param, value, port=app.bound_command_port)
    assert ack and not ack["ok"] and reason in ack["reason"] and ms <= 200.0, ack
    time.sleep(0.05)
    assert app.core.params == before


def test_R2_11_repeated_request_not_applied_twice(app):
    port = app.bound_command_port
    a1, _ = send("set", "threshold", 150, port=port, request_id=4242)
    a2, _ = send("set", "threshold", 190, port=port, request_id=4242)     # same request id again
    assert a1 == a2 and a1["applied"] == 150
    assert _wait(lambda: app.core.detector.threshold == 150)
    time.sleep(0.05)
    assert app.core.params["threshold"] == 150

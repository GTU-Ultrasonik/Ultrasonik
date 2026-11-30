"""R2.13 / T2.13: M2 runs alone on Windows and Linux.

The single command (tests/run_all.py) runs everything here on both systems in CI.
These tests check what makes that possible: settings and camera profiles for both
systems, pathlib paths, Windows-safe file names, and the serial output through a
real pyserial port (loop://) decoded by the stand-in M3 receiver. The live camera
test is a bench test (set M2_CAMERA=1 with a camera connected).
"""
import os
import re
import threading
import time

import pytest

from helpers import cfg
from m2vision import config, synth
from m2vision.capture import SyntheticSource
from m2vision.pipeline import SerialOut, VisionApp
from serial_receiver import HeightReceiver


def test_R2_13_settings_and_profiles_for_both_systems():
    c = cfg()
    assert c["camera"]["width"] == 640 and c["camera"]["fps"] >= 60
    for system, backend in (("windows", "MSMF"), ("linux", "V4L2")):
        p = config.load_camera_profile(system)
        assert p["backends"][0] == backend and p["buffer_size"] == 1
        assert p["exposure"] is not None and p["autofocus"] == 0      # manual exposure and focus
    assert config.resolve("config/calibration.json").is_absolute()


def test_R2_13_file_names_are_windows_safe():
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    assert not re.search(r'[<>:"/\\|?*]', f"report_{config.system_name()}_{stamp}.md")


def test_R2_13_serial_frames_decoded_by_m3_standin(record):
    out = SerialOut("loop://")
    msgs, recs = [], []
    rx = HeightReceiver()
    stop = threading.Event()

    def m3_reads():                                   # the stand-in M3 reads the port while M2 runs
        while not stop.is_set() or out.ser.in_waiting:
            n = out.ser.in_waiting
            if n:
                recs.extend(rx.feed(out.ser.read(n)))
            else:
                time.sleep(0.002)

    reader = threading.Thread(target=m3_reads, daemon=True)
    reader.start()
    app = VisionApp(cfg(), SyntheticSource(synth.make("wave", duration_s=2.0), realtime=True), serial_out=out,
                    on_message=lambda m, *_: msgs.append(m)).start()
    assert app.wait(10.0)
    time.sleep(0.1)
    stop.set()
    reader.join(2.0)
    app.stop()
    assert out.dropped == 0
    assert len(recs) == len(msgs) and rx.dec.crc_errors == 0 and rx.sessions == 1
    assert [r["seq"] for r in recs] == list(range(1, len(recs) + 1))
    assert all(r["frame_no"] == m.frame_no and r["raw_valid"] == m.raw_valid and r["filt_valid"] == m.filt_valid
               for r, m in zip(recs, msgs))
    ok = record("R2.13", "serial frames decoded by the M3 stand-in (2 s, 60 fps)", len(recs), 100, ">=", "frames")
    assert ok


@pytest.mark.skipif(os.environ.get("M2_CAMERA") != "1", reason="bench test: needs the camera (set M2_CAMERA=1)")
def test_R2_13_live_camera_opens_with_profile():
    from m2vision.capture import CameraSource

    c = cfg()["camera"]
    src = CameraSource(c["index"], c["width"], c["height"], c["fps"], config.load_camera_profile())
    try:
        f = src.read()
        assert f is not None and f.image.shape[:2] == (c["height"], c["width"])
    finally:
        src.close()

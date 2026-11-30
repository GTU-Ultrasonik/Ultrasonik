"""R2.12 / T2.12: a failure never sends wrong data and recovers by itself.

(a) Estimator errors are forced: the raw height continues, the filtered height
    is invalid on those frames, and the filter recovers afterwards.
(b) The program is killed under the supervisor: a new program (new session id)
    sends heights again within 2 s.
"""
import os
import signal
import socket
import subprocess
import sys
import threading
import time
import json

import numpy as np

from conftest import ROOT
from helpers import run
from m2vision import synth
from m2vision.pipeline import VisionCore
from helpers import cfg


def test_R2_12_estimator_error_raw_continues(record):
    core = VisionCore(cfg())
    real_step = core.est.step
    fail = set(range(120, 130)) | set(range(300, 302)) | {450}

    def faulty(frame_no, t, h):
        if frame_no in fail:
            raise RuntimeError("forced estimator error")
        return real_step(frame_no, t, h)

    core.est.step = faulty
    r = run(synth.make("wave", duration_s=10.0), core=core)
    idx = np.array(sorted(fail))
    assert r.raw_valid[idx].all(), "raw height stopped with the estimator error"
    assert not r.filt_valid[idx].any(), "filtered height sent although the estimator failed"
    recovered = [r.filt_valid[i + 1:i + 6].any() for i in (129, 301, 450)]
    ok = record("R2.12", "forced estimator errors handled (raw kept, filtered invalid)", core.estimator_errors,
                len(fail), "==", "errors")
    assert ok and all(recovered)


def test_R2_12_killed_program_restarted_by_supervisor(record):
    rx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rx.bind(("127.0.0.1", 0))
    rx.settimeout(0.05)
    port = rx.getsockname()[1]
    env = dict(os.environ, PYTHONPATH=str(ROOT / "src"))
    sup = subprocess.Popen([sys.executable, "-m", "m2vision", "supervise", "--", "--source", "synth:hold",
                            "--duration", "600", "--no-command", "--udp", f"127.0.0.1:{port}"],
                           cwd=ROOT, env=env, stdout=subprocess.PIPE, text=True)
    pids: list[int] = []

    def reader():
        for line in sup.stdout:
            if "child pid" in line:
                pids.append(int(line.split("child pid")[1].split()[0]))
    threading.Thread(target=reader, daemon=True).start()

    def first_session(timeout, not_session=None):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            try:
                d = json.loads(rx.recvfrom(4096)[0])
            except socket.timeout:
                continue
            if d.get("type") == "height" and d["session"] != not_session:
                return d["session"], time.monotonic()
        return None, None

    try:
        s1, _ = first_session(15.0)
        assert s1 is not None and pids, "program did not start"
        t_kill = time.monotonic()
        os.kill(pids[-1], signal.SIGTERM if os.name == "nt" else signal.SIGKILL)
        s2, t_back = first_session(5.0, not_session=s1)
        assert s2 is not None, "no heights after the kill"
        restart_s = t_back - t_kill
        ok = record("R2.12", "killed program sends heights again (new session) after", restart_s, 2.0, "<=", "s")
        assert ok and len(pids) >= 2
    finally:
        sup.terminate()
        try:
            sup.wait(3)
        except subprocess.TimeoutExpired:
            sup.kill()
        for p in pids[1:]:
            try:
                os.kill(p, signal.SIGTERM)
            except OSError:
                pass
        rx.close()

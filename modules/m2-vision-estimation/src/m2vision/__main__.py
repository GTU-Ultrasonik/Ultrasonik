"""Command line entry point (one program, same on Windows and Linux).

    python -m m2vision run                          # live camera, settings from config/
    python -m m2vision run --source synth:wave      # synthetic video in real time (no camera)
    python -m m2vision run --source video:fixtures/videos/wave_60fps.avi
    python -m m2vision run --source synth:wave --view    # live plots and the camera strip
    python -m m2vision supervise -- --source synth:hold  # restart within 2 s if it ever stops
    python -m m2vision synth wave --glare           # write a synthetic video + ground truth

Run from the module folder with `PYTHONPATH=src`, or use `python tools/m2.py ...`.
"""
from __future__ import annotations

import argparse
import signal
import sys
import time

from . import config, synth
from .calibration import Calibration


def _make_source(spec: str, cfg: dict, realtime: bool, loop: bool, duration: float):
    from .capture import CameraSource, SyntheticSource, VideoFileSource

    if spec == "camera":
        cam = cfg["camera"]
        return CameraSource(cam["index"], cam["width"], cam["height"], cam["fps"],
                            config.load_camera_profile(cam.get("profile", "auto")))
    kind, _, arg = spec.partition(":")
    if kind == "synth":
        try:
            sc = synth.from_spec(arg, duration_s=duration)
        except ValueError as e:
            raise SystemExit(f"{e}\n{synth.from_spec.__doc__}")
        return SyntheticSource(sc, realtime=realtime, loop=loop)
    if kind == "video":
        return VideoFileSource(config.resolve(arg), realtime=realtime, loop=loop)
    raise SystemExit(f"unknown source {spec!r} (camera | synth:<hold|wave|step|slow>[,options] | video:<path>)")


def cmd_run(a: argparse.Namespace) -> int:
    from .pipeline import SerialOut, UdpOut, VisionApp, VisionCore, load_calibration

    cfg = config.load_config(a.config)
    out = cfg["outputs"]
    source = _make_source(a.source, cfg, realtime=not a.fast, loop=a.loop, duration=a.duration)
    live = a.source == "camera"           # videos are calibrated from their own marks, never saved
    cal = load_calibration(cfg) if (live and not a.recalibrate) else None
    core = VisionCore(cfg, calibration=cal, save_calibration=live)
    port = a.serial if a.serial is not None else out.get("serial_port")
    serial_out = SerialOut(port, out.get("serial_baud", 115200)) if port else None
    targets = [tuple(t.rsplit(":", 1)) for t in a.udp] if a.udp else out.get("udp_targets", [])
    udp_out = UdpOut([(h, int(p)) for h, p in targets]) if targets else None
    view = None
    if a.view:
        from .view import LiveView
        view = LiveView()
    app = VisionApp(cfg, source, core, serial_out, udp_out,
                    command_port=None if a.no_command else out.get("command_port", 5003),
                    on_message=view.push if view else None)
    print(f"m2: session {app.session:#010x}, source {a.source}, serial {port or '-'}, "
          f"udp {targets or '-'}, commands {'-' if a.no_command else out.get('command_port')}", flush=True)
    app.start()
    signal.signal(signal.SIGINT, lambda *_: app.stop_evt.set())
    try:
        if view:
            view.run(app)                      # blocks until the window is closed
        else:
            last = time.monotonic()
            while not app.wait(0.2) and not app.stop_evt.is_set():
                if a.status and time.monotonic() - last >= 1.0:
                    last = time.monotonic()
                    s = app.core.stats
                    print(f"frames {s['frames']} fps {app.core.fps_meter.fps():.1f} skipped {app.slot.skipped} "
                          f"cal {'ok' if app.core.cal_ok else 'NOT OK'} invalid "
                          f"{sum(v for k, v in s.items() if k.startswith('invalid'))}", flush=True)
    finally:
        app.stop()
    return 0


def cmd_calibrate(a: argparse.Namespace) -> int:
    """Calibrate from the marks on one camera frame and save config/calibration.json."""
    from .capture import CameraSource
    from .pipeline import VisionCore

    cfg = config.load_config(a.config)
    cam = cfg["camera"]
    src = CameraSource(cam["index"], cam["width"], cam["height"], cam["fps"],
                       config.load_camera_profile(cam.get("profile", "auto")))
    try:
        for _ in range(10):                    # let exposure settle
            f = src.read()
        core = VisionCore(cfg, save_calibration=True)
        ok, reason = core._calibrate(f.image)
    finally:
        src.close()
    print(("calibrated: " if ok else "calibration failed: ") + reason)
    if ok:
        c: Calibration = core.cal
        print(f"saved {config.resolve(cfg['calibration_file'])}; marks at {[round(x, 1) for x in c.mark_cols]}")
    return 0 if ok else 1


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv[:1] == ["supervise"]:
        from .supervisor import main as sup
        return sup(argv[1:])
    if argv[:1] == ["synth"]:
        return synth.main(argv[1:])
    ap = argparse.ArgumentParser(prog="m2vision", description="M2 vision and height estimation")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="run the vision program")
    r.add_argument("--config", help="settings file (default: config/m2_config.json, else the example)")
    r.add_argument("--source", default="camera", help="camera | synth:<scenario>[,glare][,flicker][,h=..][,amp=..][,drop=t:s]... "
                   "(see synth.from_spec) | video:<path>")
    r.add_argument("--duration", type=float, default=60.0, help="synthetic video length, s")
    r.add_argument("--loop", action="store_true", help="repeat a video or synthetic source")
    r.add_argument("--fast", action="store_true", help="do not pace videos in real time")
    r.add_argument("--serial", help="serial port to M3 (overrides the config)")
    r.add_argument("--udp", action="append", help="UDP target host:port (repeatable; overrides the config)")
    r.add_argument("--no-command", action="store_true", help="do not listen for commands")
    r.add_argument("--recalibrate", action="store_true", help="ignore the saved calibration")
    r.add_argument("--status", action="store_true", help="print a status line every second")
    r.add_argument("--view", action="store_true", help="live plots (matplotlib)")
    r.set_defaults(func=cmd_run)
    c = sub.add_parser("calibrate", help="calibrate the live camera from the tube marks")
    c.add_argument("--config")
    c.set_defaults(func=cmd_calibrate)
    a = ap.parse_args(argv)
    return a.func(a)


if __name__ == "__main__":
    raise SystemExit(main())
"""Plays the control board (M3) for the game board in the zone game (contract 1.1.0).

It sends game_in at 30 Hz with the height of a simulated ball and reads game_out. The
player's knob value in game_out drives a simulated blower, and the blower moves the ball,
the way M3 and the rig would. So turning the real potentiometer on a real game board moves
the simulated ball and the game on the LED strips is played for real.

    # without the board: the real game logic in the virtual game board, an automatic player
    python standins/control_board_script.py --virtual --auto --ascii
    # with the game board on a serial port (CP2102 on GPIO16/17): turn the knob, press a button
    python standins/control_board_script.py --port COM5

--csv FILE logs every game_out.
"""
from __future__ import annotations

import argparse
import csv
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODULE = HERE.parent
REPO = MODULE.parents[1]
sys.path.insert(0, str(REPO / "shared" / "contract" / "python"))
from ultrasonik_contract import binary  # noqa: E402

TICK, TICK_DONE = 0xF0, 0xF1
STRIPS, LEDS, ZONES = 7, 8, 6
PHASES = ["waiting", "countdown", "playing", "paused", "over"]
RANGE_LO, RANGE_HI = 100, 700  # usable range sent in game_in: strips every 100 mm


def build_vgame(out_dir: Path) -> Path:
    """Compiles the virtual game board with gcc (MinGW-w64 on Windows)."""
    cc = shutil.which("gcc")
    if cc is None:
        raise RuntimeError("gcc not on PATH")
    exe = out_dir / ("vgame.exe" if sys.platform == "win32" else "vgame")
    subprocess.run([cc, "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-I", str(MODULE / "src/game/core"), "-I", str(REPO / "shared/contract/cpp"),
                    str(HERE / "vgame/vgame.c"), str(MODULE / "src/game/core/game_core.c"), "-o", str(exe)],
                   check=True)
    return exe


@dataclass
class Tick:
    now: int
    outs: list[dict] = field(default_factory=list)  # game_out frames, with their seq
    buzzer: bool = False
    leds: list[list[int]] = field(default_factory=list)  # [strip][led], strip 0 lowest
    presses: int = 0  # buttons counted by the board since it started


class VirtualBoard:
    """Lock-step: every step() advances the board's clock to `now`."""

    def __init__(self, exe: Path, seed: int = 396):
        self.p = subprocess.Popen([str(exe), str(seed)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.dec = binary.Decoder()
        self.seq_in = binary.SeqTracker()
        self.old_outs = 0

    def send(self, data: bytes) -> None:
        assert self.p.stdin is not None
        self.p.stdin.write(data)

    def step(self, now: int, buttons: int, knob_pm: int) -> Tick:
        self.send(binary.encode_frame(TICK, 1, now, struct.pack("<IBH", now, buttons, knob_pm)))
        self.p.stdin.flush()  # type: ignore[union-attr]
        tick = Tick(now)
        while True:
            chunk = self.p.stdout.read1(4096)  # type: ignore[union-attr]
            if not chunk:
                raise RuntimeError("virtual game board stopped")
            for f in self.dec.feed(chunk):
                if f.type == binary.GAME_OUT:
                    if self.seq_in.accept(f.session, f.seq) == "old":
                        self.old_outs += 1
                        continue
                    tick.outs.append({**f.fields(), "seq": f.seq})
                elif f.type == TICK_DONE:
                    tick.buzzer = f.payload[4] == 1
                    d = f.payload[5:]
                    tick.leds = [list(d[s * LEDS:(s + 1) * LEDS]) for s in range(STRIPS)]
                    (tick.presses,) = struct.unpack("<H", d[STRIPS * LEDS:STRIPS * LEDS + 2])
                    return tick

    def close(self) -> None:
        if self.p.stdin:
            self.p.stdin.close()
        self.p.wait(timeout=5)


class FakeRig:
    """M3 + blower + ball, as simple as possible: the blower follows the knob with a lag,
    the ball is pushed up by the blower against its weight and its own drag. knob 500 holds
    the ball still; more lifts it, less lets it sink."""

    HOVER_PM = 500

    def __init__(self) -> None:
        self.blower = 0.0  # per mille
        self.h = 20.0      # mm, resting on the grille
        self.v = 0.0       # mm/s

    def step(self, dt: float, knob_pm: int) -> None:
        self.blower += (knob_pm - self.blower) * min(1.0, dt / 0.15)
        push = 9810.0 * ((self.blower / self.HOVER_PM) ** 2 - 1.0) * 0.08
        self.v += (push - 3.0 * self.v) * dt
        self.h += self.v * dt
        if self.h <= 20.0:
            self.h, self.v = 20.0, max(0.0, self.v)
        if self.h >= 950.0:
            self.h, self.v = 950.0, min(0.0, self.v)


class ControlBoard:
    """M3's side of the game link: session, sequence numbers, game_in at 30 Hz."""

    def __init__(self, enabled: bool = True, lo: int = RANGE_LO, hi: int = RANGE_HI):
        self.session = random.getrandbits(32)
        self.seq = 0
        self.enabled, self.lo, self.hi = enabled, lo, hi

    def game_in(self, ball_mm: int | None) -> bytes:
        f = binary.encode("game_in", self.session, self.seq, {
            "ball_mm": binary.BALL_INVALID if ball_mm is None else int(ball_mm), "range_lo_mm": self.lo,
            "range_hi_mm": self.hi, "game_enabled": int(self.enabled), "obstacle_speed": 3})
        self.seq += 1
        return f


def zone_centre(z: int) -> float:
    return RANGE_LO + (RANGE_HI - RANGE_LO) / ZONES * (z + 0.5)


class AutoPlayer:
    """Turns the knob like a careful player: towards the centre of the target zone."""

    def __init__(self) -> None:
        self.last_h = None

    def knob(self, h: float, zone: int, dt: float) -> int:
        v = 0.0 if self.last_h is None else (h - self.last_h) / dt
        self.last_h = h
        k = FakeRig.HOVER_PM + 0.6 * (zone_centre(zone) - h) - 0.35 * v
        return int(max(0, min(1000, k)))


def ascii_strips(leds: list[list[int]], h: float, zone: int) -> str:
    sym = {0: ".", 1: "#", 2: "@", 3: ":", 4: "+", 5: "x"}
    rows = []
    for s in range(STRIPS - 1, -1, -1):
        strip_mm = RANGE_LO + (RANGE_HI - RANGE_LO) / ZONES * s
        line = f"{s + 1} {''.join(sym[x] for x in leds[s])}  {strip_mm:4.0f} mm"
        rows.append(line)
        if s > 0:
            lo = RANGE_LO + (RANGE_HI - RANGE_LO) / ZONES * (s - 1)
            mark = "o ball" if lo <= h < lo + (RANGE_HI - RANGE_LO) / ZONES else ""
            tag = "<- target" if s - 1 == zone else ""
            rows.append(f"  {' ' * LEDS}  {mark:7}{tag}")
    return "\n".join(rows)


def run_virtual(args: argparse.Namespace) -> int:
    tmp = Path(tempfile.mkdtemp())
    board = VirtualBoard(build_vgame(tmp), seed=args.seed)
    cb, rig, player = ControlBoard(), FakeRig(), AutoPlayer()
    zone, in_zone, phase, score, knob_out = 0, False, 0, 0, 0
    writer = csv.writer(open(args.csv, "w", newline="")) if args.csv else None
    if writer:
        writer.writerow(["t_ms", "seq", "zone", "in_zone", "phase", "score", "knob_pm", "ball_mm"])
    leds: list[list[int]] = [[0] * LEDS for _ in range(STRIPS)]
    t = 0
    while t <= args.seconds * 1000:
        if t % 33 == 0:
            board.send(cb.game_in(round(rig.h)))
        buttons = 1 if 200 <= t < 240 else 0  # one press: start the game
        knob = player.knob(rig.h, zone, 0.001) if args.auto else args.knob
        tick = board.step(t, buttons, knob)
        leds = tick.leds
        for o in tick.outs:
            zone, in_zone, phase, score, knob_out = o["zone"], bool(o["in_zone"]), o["phase"], o["score"], o["knob_pm"]
            if writer:
                writer.writerow([t, o["seq"], zone, int(in_zone), PHASES[phase], score, knob_out, round(rig.h)])
        rig.step(0.001, knob_out)  # M3 drives the blower from game_out's knob (0 outside "playing")
        if args.ascii and t % 1000 == 0:
            print(f"\n t={t / 1000:5.1f} s  phase={PHASES[phase]:9s} score={score:3d} zone={zone + 1} "
                  f"in_zone={'yes' if in_zone else 'no '} knob={knob_out:4d} ball={rig.h:5.0f} mm"
                  f"{'  BEEP' if tick.buzzer else ''}\n{ascii_strips(leds, rig.h, zone)}")
        if PHASES[phase] == "over" and t > 2000:
            break
        t += 1
    board.close()
    shutil.rmtree(tmp, ignore_errors=True)
    print(f"game finished: phase={PHASES[phase]} score={score} at {t / 1000:.1f} s")
    return 0


def run_serial(args: argparse.Namespace) -> int:
    import serial  # pyserial, only needed with a real board
    cb, rig = ControlBoard(), FakeRig()
    dec, track = binary.Decoder(), binary.SeqTracker()
    state = {"zone": 0, "in_zone": 0, "phase": 0, "score": 0, "knob_pm": 0}
    with serial.Serial(args.port, 115200, timeout=0) as port:
        t0 = time.monotonic()
        next_in = t0
        last = t0
        last_print = 0.0
        while time.monotonic() - t0 < args.seconds:
            now = time.monotonic()
            if now >= next_in:
                next_in += 1 / 30
                port.write(cb.game_in(round(rig.h)))
            for f in dec.feed(port.read(512)):
                if f.type == binary.GAME_OUT and track.accept(f.session, f.seq) != "old":
                    o = f.fields()
                    if (o["phase"], o["zone"], o["score"]) != (state["phase"], state["zone"], state["score"]):
                        print(f"{now - t0:7.2f} s  phase={PHASES[o['phase']]} zone={o['zone'] + 1} "
                              f"score={o['score']}")
                    state.update(o)
            rig.step(now - last, state["knob_pm"])
            last = now
            if now - last_print > 0.5:
                last_print = now
                print(f"{'':10} knob={state['knob_pm']:4d}  ball={rig.h:5.0f} mm  "
                      f"in_zone={'yes' if state['in_zone'] else 'no'}", flush=True)
            time.sleep(0.002)
    print(f"crc errors: {dec.crc_errors}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--virtual", action="store_true")
    ap.add_argument("--port", default=None)
    ap.add_argument("--seconds", type=float, default=70)
    ap.add_argument("--seed", type=int, default=396)
    ap.add_argument("--auto", action="store_true", help="virtual: an automatic player turns the knob")
    ap.add_argument("--knob", type=int, default=500, help="virtual without --auto: fixed knob value")
    ap.add_argument("--ascii", action="store_true")
    ap.add_argument("--csv", default=None)
    args = ap.parse_args()
    if args.port:
        return run_serial(args)
    return run_virtual(args)


if __name__ == "__main__":
    sys.exit(main())

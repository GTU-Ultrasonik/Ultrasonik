"""Plays the control board (M3) for the game board: sends game_in at 30 Hz with a
fake ball height and reads game_out. The fake ball follows the game's target level
like M3 would, and drops onto the grille after a hit (M3 stops the blowers).

    # without the board: the real game logic in the virtual game board
    python standins/control_board_script.py --virtual --seconds 60 --auto --ascii
    # with the game board on a serial port (buttons pressed by hand or by the press robot)
    python standins/control_board_script.py --port COM5 --seconds 120

--auto plays the buttons (dodges obstacles) in virtual mode; --dodge-until S stops
dodging after S seconds so a hit happens. --csv FILE logs every game_out.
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
LEVELS, COLS = 8, 7
PHASES = ["waiting", "countdown", "playing", "paused", "over"]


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
    grid: list[list[int]] = field(default_factory=list)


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

    def step(self, now: int, buttons: int) -> Tick:
        self.send(binary.encode_frame(TICK, 1, now, struct.pack("<IB", now, buttons)))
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
                    g = f.payload[5:]
                    tick.grid = [list(g[lv * COLS:(lv + 1) * COLS]) for lv in range(LEVELS)]
                    return tick

    def close(self) -> None:
        if self.p.stdin:
            self.p.stdin.close()
        self.p.wait(timeout=5)


class FakeBall:
    """The ball as M3 would move it: towards the centre of the target level, with a lag.
    After a hit M3 stops the blowers and the ball falls onto the grille."""

    def __init__(self, lo: int = 100, hi: int = 900, tau_s: float = 0.35):
        self.lo, self.hi, self.tau = lo, hi, tau_s
        self.h = float(lo + (hi - lo) / LEVELS / 2)
        self.dropped = False

    def target_mm(self, level: int) -> float:
        return self.lo + (self.hi - self.lo) / LEVELS * (level + 0.5)

    def step(self, dt_s: float, level: int, hit: bool) -> None:
        if hit:
            self.dropped = True
        goal = 20.0 if self.dropped else self.target_mm(level)
        self.h += (goal - self.h) * min(1.0, dt_s / self.tau)


class ControlBoard:
    """M3's side of the game link: session, sequence numbers, game_in at 30 Hz."""

    def __init__(self, enabled: bool = True, speed: int = 5, lo: int = 100, hi: int = 900):
        self.session = random.getrandbits(32)
        self.seq = 0
        self.enabled, self.speed, self.lo, self.hi = enabled, speed, lo, hi

    def game_in(self, ball_mm: int | None) -> bytes:
        f = binary.encode("game_in", self.session, self.seq, {
            "ball_mm": binary.BALL_INVALID if ball_mm is None else int(ball_mm), "range_lo_mm": self.lo,
            "range_hi_mm": self.hi, "game_enabled": int(self.enabled), "obstacle_speed": self.speed})
        self.seq += 1
        return f


def auto_buttons(grid: list[list[int]], target: int, t_ms: int, last_press: list[int]) -> int:
    """A simple player: if an obstacle is close at the target level, move to a free level."""
    if t_ms - last_press[0] < 120:
        return 0
    danger = {lv for lv in range(LEVELS) for c in range(3) if grid and grid[lv][c] == 1}
    if target not in danger:
        return 0
    for d in (1, -1, 2, -2, 3, -3):
        lv = target + d
        if 0 <= lv < LEVELS and lv not in danger:
            last_press[0] = t_ms
            return 1 if d > 0 else 2
    return 0


def ascii_grid(grid: list[list[int]]) -> str:
    sym = {0: ".", 1: "X", 2: "O", 3: "-", 4: ":"}
    return "\n".join(f"{lv + 1} " + " ".join(sym[grid[lv][c]] for c in range(COLS - 1, -1, -1))
                     for lv in range(LEVELS - 1, -1, -1))


def run_virtual(args: argparse.Namespace) -> int:
    tmp = Path(tempfile.mkdtemp())
    board = VirtualBoard(build_vgame(tmp), seed=args.seed)
    cb, ball = ControlBoard(speed=args.speed), FakeBall()
    target, hit, phase, score = 0, False, 0, 0
    last_press = [-10_000]
    press_hold, press_hold_buttons = 0, 0
    writer = csv.writer(open(args.csv, "w", newline="")) if args.csv else None
    if writer:
        writer.writerow(["t_ms", "seq", "target_level", "hit", "phase", "score"])
    grid: list[list[int]] = []
    t = 0
    first_press = True
    while t <= args.seconds * 1000:
        if t % 33 == 0:
            board.send(cb.game_in(round(ball.h)))
        buttons = 0
        if press_hold > 0:
            buttons, press_hold = press_hold_buttons, press_hold - 1
        elif first_press and t >= 200:
            press_hold_buttons, press_hold, first_press = 1, 40, False  # start: countdown
        elif args.auto and (args.dodge_until is None or t < args.dodge_until * 1000) and PHASES[phase] == "playing":
            b = auto_buttons(grid, target, t, last_press)
            if b:
                press_hold_buttons, press_hold = b, 40
        tick = board.step(t, buttons)
        grid = tick.grid
        for o in tick.outs:
            target, hit, phase, score = o["target_level"], bool(o["hit"]), o["phase"], o["score"]
            if writer:
                writer.writerow([t, o["seq"], target, int(hit), PHASES[phase], score])
        ball.step(0.001, target, hit)
        if args.ascii and t % 1000 == 0:
            print(f"\n t={t / 1000:5.1f} s  phase={PHASES[phase]:9s} score={score:3d} target={target + 1} "
                  f"ball={ball.h:5.0f} mm{'  BUZZ' if tick.buzzer else ''}\n{ascii_grid(grid)}")
        if PHASES[phase] == "over" and ball.h < 30:
            break
        t += 1
    board.close()
    shutil.rmtree(tmp, ignore_errors=True)
    print(f"game finished: phase={PHASES[phase]} hit={hit} score={score} at {t / 1000:.1f} s")
    return 0


def run_serial(args: argparse.Namespace) -> int:
    import serial  # pyserial, only needed with a real board
    cb, ball = ControlBoard(speed=args.speed), FakeBall()
    dec, track = binary.Decoder(), binary.SeqTracker()
    target, hit, phase, score = 0, False, 0, 0
    with serial.Serial(args.port, 115200, timeout=0) as port:
        t0 = time.monotonic()
        next_in = t0
        last = t0
        while time.monotonic() - t0 < args.seconds:
            now = time.monotonic()
            if now >= next_in:
                next_in += 1 / 30
                port.write(cb.game_in(round(ball.h)))
            for f in dec.feed(port.read(512)):
                if f.type == binary.GAME_OUT and track.accept(f.session, f.seq) != "old":
                    o = f.fields()
                    changed = (o["target_level"], o["hit"], o["phase"], o["score"]) != (target, hit, phase, score)
                    target, hit, phase, score = o["target_level"], bool(o["hit"]), o["phase"], o["score"]
                    if changed:
                        print(f"{now - t0:7.2f} s  target={target + 1} phase={PHASES[phase]} hit={hit} score={score}")
            ball.step(now - last, target, hit)
            last = now
            time.sleep(0.002)
    print(f"crc errors: {dec.crc_errors}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--virtual", action="store_true")
    ap.add_argument("--port", default=None)
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--speed", type=int, default=5)
    ap.add_argument("--seed", type=int, default=396)
    ap.add_argument("--auto", action="store_true")
    ap.add_argument("--dodge-until", type=float, default=None)
    ap.add_argument("--ascii", action="store_true")
    ap.add_argument("--csv", default=None)
    args = ap.parse_args()
    if args.port:
        return run_serial(args)
    return run_virtual(args)


if __name__ == "__main__":
    sys.exit(main())

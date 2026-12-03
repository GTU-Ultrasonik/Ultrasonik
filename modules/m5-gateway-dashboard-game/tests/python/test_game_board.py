"""Game board over its serial frames, against the control-board script: the real game
logic in the virtual game board (R5.10, R5.11, R5.12 at the frame level; full game)."""
from __future__ import annotations

import pytest

from control_board_script import PHASES, ControlBoard, FakeBall, VirtualBoard, auto_buttons, build_vgame


@pytest.fixture(scope="module")
def vgame(tmp_path_factory):
    return build_vgame(tmp_path_factory.mktemp("vgame"))


def run_until(board, cb, ball, t, end, buttons_at=lambda t: 0, send_in=True, outs=None, ball_mm=None):
    last = None
    while t < end:
        if send_in and t % 33 == 0:
            board.send(cb.game_in(round(ball.h) if ball_mm is None else ball_mm))
        tick = board.step(t, buttons_at(t))
        for o in tick.outs:
            last = o
            if outs is not None:
                outs.append((t, o))
        t += 1
    return t, last


def press(t0, hold=40, bit=1):
    return lambda t: bit if t0 <= t < t0 + hold else 0


def test_full_game_against_control_board_script(vgame, record):
    board, cb, ball = VirtualBoard(vgame, seed=11), ControlBoard(speed=5), FakeBall()
    outs = []
    t, _ = run_until(board, cb, ball, 0, 300, press(100), outs=outs)
    grid, target, phase, last_press = [], 0, 0, [-10_000]
    hold = (0, 0)
    while t < 120_000:
        if t % 33 == 0:
            board.send(cb.game_in(round(ball.h)))
        b = 0
        if hold[1] > t:
            b = hold[0]
        elif t < 25_000 and PHASES[phase] == "playing":
            nb = auto_buttons(grid, target, t, last_press)
            if nb:
                hold = (nb, t + 40)
                b = nb
        tick = board.step(t, b)
        grid = tick.grid
        for o in tick.outs:
            outs.append((t, o))
            target, phase = o["target_level"], o["phase"]
            ball.step(0, target, bool(o["hit"]))
        ball.step(0.001, target, False)
        if PHASES[phase] == "over":
            break
        t += 1
    board.close()
    phases = [PHASES[o["phase"]] for _, o in outs]
    score = outs[-1][1]["score"]
    seqs = [o["seq"] for _, o in outs]
    passed = {"countdown", "playing", "over"} <= set(phases) and score > 0 and ball.dropped \
        and seqs == sorted(seqs) and board.old_outs == 0
    record("R5.11", "one full game against the control-board script", f"score {score}, hit at {t / 1000:.1f} s",
           passed, "waiting → countdown → playing → over; the fake M3 drops the ball after the hit")
    assert passed


def test_R5_11_hit_reported_within_50ms_at_frame_level(vgame, record):
    """Ball held at one level, no dodging: the first hit's game_out must follow the step that
    caused it within 50 ms (here: in the same 1 ms tick)."""
    board, cb, ball = VirtualBoard(vgame, seed=3), ControlBoard(speed=10), FakeBall()
    outs = []
    t, _ = run_until(board, cb, ball, 0, 300, press(100), outs=outs)
    prev_obstacle_at_tube = False
    hit_at, step_at = None, None
    while t < 200_000 and hit_at is None:
        if t % 33 == 0:
            board.send(cb.game_in(450))
        tick = board.step(t, 0)
        lv = 3  # 450 mm in 100..900 -> level 3 (0-based)
        at_tube = tick.grid and tick.grid[lv][0] == 1
        if at_tube and not prev_obstacle_at_tube:
            step_at = t
        prev_obstacle_at_tube = bool(at_tube)
        for o in tick.outs:
            if o["hit"]:
                hit_at = t
        t += 1
    board.close()
    delay = None if hit_at is None or step_at is None else hit_at - step_at
    passed = delay is not None and delay <= 50
    record("R5.11", "game_out hit within 50 ms (frames, virtual board)", f"{delay} ms", passed,
           "time from the obstacle reaching column 1 at the ball's level to game_out with hit")
    assert passed


def test_R5_12_pause_without_game_in_and_resume(vgame, record):
    board, cb, ball = VirtualBoard(vgame, seed=5), ControlBoard(speed=3), FakeBall()
    outs = []
    t, last = run_until(board, cb, ball, 0, 3600, press(100), outs=outs, ball_mm=450)
    assert PHASES[last["phase"]] == "playing"
    # the last new game_in, then only repeats of it (old sequence number): they must not keep it alive
    old = cb.game_in(450)
    board.send(old)
    board.step(t, 0)
    stop_at = t
    t += 1
    paused_at = None
    while t < stop_at + 600:
        if t % 33 == 0:
            board.send(old)  # same sequence number again: ignored
        for o in board.step(t, 0).outs:
            if PHASES[o["phase"]] == "paused" and paused_at is None:
                paused_at = t
        t += 1
    t, last = run_until(board, cb, ball, t, t + 200, ball_mm=450)
    board.close()
    delay = None if paused_at is None else paused_at - stop_at
    resumed = PHASES[last["phase"]] == "playing"
    passed = delay is not None and delay <= 200 and resumed
    record("R5.12", "paused within 200 ms after game_in stops; resumes", f"paused after {delay} ms, resumed {resumed}",
           passed, "measured from the last new game_in; repeats of it (old sequence number) every 33 ms were ignored")
    assert passed


def test_R5_10_press_script_200_presses(vgame, record):
    """Press robot: 200 presses, quick and slow, with contact bounce; alternating up/down
    so every counted press changes the target level."""
    board, cb, ball = VirtualBoard(vgame, seed=1), ControlBoard(enabled=False), FakeBall()
    schedule = []
    t = 50
    for i in range(200):
        hold, gap = (45, 45) if i % 2 else (300, 250)
        bit = 1 if i % 2 == 0 else 2
        schedule.append((t, t + hold, bit))
        t += hold + gap
    end = t + 100

    def buttons(now):
        for a, b, bit in schedule:
            if a <= now < b:
                # bounce: chatter for the first and last 6 ms of each press
                if now - a < 6 or b - now <= 6:
                    return bit if (now % 2) == 0 else 0
                return bit
        return 0
    outs = []
    run_until(board, cb, ball, 0, end, buttons, outs=outs)
    board.close()
    targets = [o["target_level"] for _, o in outs]
    changes = sum(1 for a, b in zip(targets, targets[1:]) if a != b)
    passed = changes == 200
    record("R5.10", "200 presses quick and slow → each counted once (frames)", f"{changes} target changes", passed,
           "press script on the virtual board, 6 ms bounce at both edges")
    assert passed

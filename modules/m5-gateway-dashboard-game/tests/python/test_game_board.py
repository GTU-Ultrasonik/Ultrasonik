"""Zone game over its serial frames, against the control-board script: the real game logic
in the virtual game board (R5.10, R5.11, R5.12 at the frame level; a full game)."""
from __future__ import annotations

import pytest

from control_board_script import (PHASES, AutoPlayer, ControlBoard, FakeRig, VirtualBoard, build_vgame,
                                  zone_centre)


@pytest.fixture(scope="module")
def vgame(tmp_path_factory):
    return build_vgame(tmp_path_factory.mktemp("vgame"))


def start_playing(board, cb, t=0, ball_mm=20):
    """game_in every 33 ms, one button press, then the 3 s countdown. Returns (t, last game_out)."""
    last = None
    while t < 3600:
        if t % 33 == 0:
            board.send(cb.game_in(ball_mm))
        tick = board.step(t, 1 if 200 <= t < 240 else 0, 500)
        for o in tick.outs:
            last = o
        t += 1
    assert PHASES[last["phase"]] == "playing"
    return t, last


def test_full_game_against_control_board_script(vgame, record):
    """The script plays M3: the knob in game_out drives a simulated blower and ball."""
    board, cb, rig, player = VirtualBoard(vgame, seed=11), ControlBoard(), FakeRig(), AutoPlayer()
    outs, t, zone, knob_out = [], 0, 0, 0
    playing_from = playing_to = None
    while t < 70_000:
        if t % 33 == 0:
            board.send(cb.game_in(round(rig.h)))
        tick = board.step(t, 1 if 200 <= t < 240 else 0, player.knob(rig.h, zone, 0.001))
        for o in tick.outs:
            outs.append((t, o))
            zone, knob_out = o["zone"], o["knob_pm"]
            ph = PHASES[o["phase"]]
            if ph == "playing" and playing_from is None:
                playing_from = t
            if ph == "over" and playing_to is None:
                playing_to = t
        rig.step(0.001, knob_out)
        if playing_to is not None:
            break
        t += 1
    board.close()
    phases = [PHASES[o["phase"]] for _, o in outs]
    score = outs[-1][1]["score"]
    seqs = [o["seq"] for _, o in outs]
    knob_outside = [o["knob_pm"] for _, o in outs if PHASES[o["phase"]] != "playing"]
    length = None if playing_from is None or playing_to is None else playing_to - playing_from
    passed = ({"waiting", "countdown", "playing", "over"} <= set(phases) and score > 0 and length is not None
              and 60_000 <= length <= 60_050 and seqs == sorted(seqs) and board.old_outs == 0
              and not any(knob_outside))
    record("R5.11", "one full zone game against the control-board script",
           f"score {score} in {length / 1000:.2f} s of play" if length else "no end", passed,
           "waiting → countdown → playing → over; the knob drives a simulated blower and ball; "
           "knob 0 outside playing")
    assert passed


def test_R5_11_in_zone_reported_within_50ms(vgame, record):
    """The ball is put into the target zone: game_out with in_zone=1 must follow within 50 ms."""
    board, cb = VirtualBoard(vgame, seed=3), ControlBoard()
    t, last = start_playing(board, cb)
    zone = last["zone"]
    # first another zone (never reported as in the zone), then the target zone
    other = (zone + 2) % 6
    false_reports = 0
    while t % 33:
        board.step(t, 0, 500)
        t += 1
    for _ in range(30):  # 1 s in another zone
        board.send(cb.game_in(round(zone_centre(other))))
        for k in range(33):
            for o in board.step(t + k, 0, 500).outs:
                false_reports += o["in_zone"]
        t += 33
    sent_at = t
    board.send(cb.game_in(round(zone_centre(zone))))
    reported = None
    while t < sent_at + 200 and reported is None:
        for o in board.step(t, 0, 500).outs:
            if o["in_zone"]:
                reported = t
        t += 1
    board.close()
    delay = None if reported is None else reported - sent_at
    passed = delay is not None and delay <= 50 and false_reports == 0
    record("R5.11", "in the zone only inside the target zone; game_out within 50 ms (frames)",
           f"{delay} ms; {false_reports} false reports from another zone", passed, "virtual game board")
    assert passed


def test_R5_12_pause_without_game_in_and_resume(vgame, record):
    board, cb = VirtualBoard(vgame, seed=5), ControlBoard()
    t, _ = start_playing(board, cb, ball_mm=450)
    # the last new game_in, then only repeats of it (old sequence number): they must not keep it alive
    old = cb.game_in(450)
    board.send(old)
    board.step(t, 0, 500)
    stop_at = t
    t += 1
    paused_at, knob_paused = None, []
    while t < stop_at + 600:
        if t % 33 == 0:
            board.send(old)
        for o in board.step(t, 0, 500).outs:
            if PHASES[o["phase"]] == "paused":
                knob_paused.append(o["knob_pm"])
                if paused_at is None:
                    paused_at = t
        t += 1
    last = None
    for _ in range(200):
        if t % 33 == 0:
            board.send(cb.game_in(450))
        for o in board.step(t, 0, 500).outs:
            last = o
        t += 1
    board.close()
    delay = None if paused_at is None else paused_at - stop_at
    resumed = PHASES[last["phase"]] == "playing"
    passed = delay is not None and delay <= 200 and resumed and not any(knob_paused)
    record("R5.12", "paused within 200 ms after game_in stops; resumes", f"paused after {delay} ms, resumed {resumed}",
           passed, "measured from the last new game_in; repeats of it (old sequence number) were ignored; knob 0 "
           "while paused")
    assert passed


def test_R5_10_press_script_200_presses(vgame, record):
    """Press robot: 200 presses, quick and slow, with contact bounce, on both buttons."""
    board, cb = VirtualBoard(vgame, seed=1), ControlBoard(enabled=False)
    schedule = []
    t = 50
    for i in range(200):
        hold, gap = (45, 45) if i % 2 else (300, 250)
        bit = 1 if (i % 4) < 2 else 2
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
    presses = 0
    for now in range(end):
        if now % 33 == 0:
            board.send(cb.game_in(20))
        presses = board.step(now, buttons(now), 0).presses
    board.close()
    passed = presses == 200
    record("R5.10", "200 presses quick and slow → each counted once (frames)", f"{presses} counted", passed,
           "press script on the virtual board, both buttons, 6 ms bounce at both edges")
    assert passed

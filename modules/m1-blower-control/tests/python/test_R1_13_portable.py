"""R1.13 / T1.13: M1 runs alone on Windows and Linux.

The single command (tests/run_all.py) builds the firmware, runs the native tests and the
tool against the simulated blower, and writes the report; CI runs it on both systems.
Here: the virtual board builds from the sources with gcc on this system, and the tool
and the board understand each other over the real frames (re-arm, run, link loss,
E-stop, faults), measured in 1 ms steps.
"""
from m1link import (FCMD_ENABLE, SIM_ESTOP, SIM_NO_SIGNAL, M3Player, VirtualBoard,
                    build_vboard)


def test_R1_13_virtual_board_builds_from_source():
    exe = build_vboard(force=True)
    assert exe.exists()


def test_R1_13_tool_and_board_over_the_frames(record):
    link = VirtualBoard()
    m3 = M3Player(link)
    try:
        assert m3.rearm()
        m3.hold(3000, 1.5, top=2)
        s = m3.last
        assert s.state == 2 and abs(s.rpm - 3000) < 60 and s.top_pm == 700 and s.echo_seq == m3.seq
        # link loss, seen from the tool in 1 ms steps: outputs off within 100 ms
        ms = 0
        while link.outputs[0] & 3 and ms < 300:
            link.cycle(b"", ms=1)
            ms += 1
        assert ms <= 100
        record("R1.13", "link loss over the frames (tool <-> virtual board): outputs off after", ms, 100, "<=", "ms")
        assert m3.rearm()
        m3.hold(3000, 1.0)
        link.set_sim(SIM_ESTOP)
        m3.step(m3.frame_cmd(3000, 0, FCMD_ENABLE), {})
        m3.step(m3.frame_cmd(3000, 0, FCMD_ENABLE), {})
        assert m3.last.state == 4
        link.set_sim(0)
        m3.hold(3000, 0.3)
        assert m3.last.state == 0
        assert m3.rearm()
        m3.hold(3000, 1.0)
        link.set_sim(SIM_NO_SIGNAL)
        m3.hold(3000, 0.5)
        assert m3.last.state == 3 and m3.last.fault == 2
    finally:
        link.close()

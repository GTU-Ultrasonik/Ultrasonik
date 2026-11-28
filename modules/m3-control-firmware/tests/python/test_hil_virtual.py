"""R3.13: the HIL simulator runs on Windows and Linux.

Builds standins/vboard/vboard.c (the firmware's m3_core + contract code behind a pipe) with
gcc and drives it with standins/hil/hil_sim.py exactly as it would drive the real board.
Results also go to reports/generated/hil_virtual_<os>.json for tests/run_all.py.
"""
from __future__ import annotations

import json
import platform
import shutil
import subprocess
from pathlib import Path

import pytest

import hil_sim

ROOT = Path(__file__).resolve().parents[2]
RESULTS: dict[str, dict] = {}


@pytest.fixture(scope="module")
def vboard() -> Path:
    gcc = shutil.which("gcc")
    assert gcc, "gcc not found: needed for the native tests and the virtual board"
    out = ROOT / ".pio" / "vboard" / ("vboard.exe" if platform.system() == "Windows" else "vboard")
    out.parent.mkdir(parents=True, exist_ok=True)
    core = ROOT / "src" / "core"
    srcs = [ROOT / "standins" / "vboard" / "vboard.c", *sorted((core / "contract").glob("*.c")),
            *sorted((core / "m3_core").glob("*.c"))]
    cmd = [gcc, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
           f"-I{core / 'contract'}", f"-I{core / 'm3_core'}", *map(str, srcs), "-lm", "-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    yield out
    report = ROOT / "reports" / "generated" / f"hil_virtual_{platform.system().lower()}.json"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps(RESULTS, indent=2), encoding="utf-8")


def _run(vboard: Path, *argv: str, name: str | None = None):
    res = hil_sim.run(hil_sim.parse_args(["--virtual", str(vboard), *argv]))
    RESULTS[name or res.scenario] = res.__dict__
    return res


def test_R3_13_hil_sim_holds_ball_with_virtual_board(vboard):
    # Same bad data as R3.9: 5 mm noise, 5 % dropped frames, 30 ms camera delay.
    r = _run(vboard, "--scenario", "hold", "--duration", "35", "--settle", "15",
             "--noise-mm", "5", "--drop", "0.05", "--seed", "7", name="hold_bad_data")
    assert r.final_state == "Run" and r.m1_state == hil_sim.ct.M1_RUN
    assert r.crc_errors == 0
    assert r.fan_cmds >= 100 * 34  # fan_cmd at least every 10 ms once running (R3.4)
    assert r.mean_err_mm <= 30.0, r
    assert r.p2p_mm <= 50.0, r


def test_R3_13_hil_sim_starts_board_with_json_commands_and_reads_status(vboard):
    r = _run(vboard, "--scenario", "hold", "--duration", "6", "--settle", "4", "--seed", "9",
             name="start_and_status")
    reset, start = r.acks[0], r.acks[1]
    assert reset["cmd"] == "reset" and reset["ok"] and reset["pending"]  # waits for M1 armed
    assert start["cmd"] == "start" and start["ok"], r.acks
    assert r.started_at_s is not None and r.started_at_s < 1.0
    assert r.bad_json == 0
    assert 6 * 30 * 0.95 <= r.status_msgs <= 6 * 30 * 1.05  # 30 Hz
    st = r.last_status
    assert st["type"] == "status" and st["src"] == "m3" and st["state"] == "run"
    assert st["diag"]["heights_used"] > 0 and st["diag"]["net_bad"] == 0


def test_R3_7_hil_targets_played_on_time_despite_network_delay(vboard):
    # M4 stand-in: 0.2 Hz wave +-100 mm, 30 Hz, 200 ms ahead, own clock, delay 0-150 ms.
    r = _run(vboard, "--scenario", "targets", "--duration", "40", "--settle", "15",
             "--max-delay", "0.150", "--seed", "10")
    assert r.final_state == "Run" and r.bad_json == 0
    assert r.targets_sent >= 30 * 29
    assert r.last_status["diag"]["targets_refused"] < r.targets_sent * 0.6  # reordered ones only
    assert r.target_err_max_mm is not None and r.target_err_max_mm <= 5.0, r  # T3.7


def test_R3_10_hil_live_commands_checked_while_flying(vboard):
    r = _run(vboard, "--scenario", "commands", "--duration", "18", "--settle", "15", "--seed", "11")
    by = {(a["cmd"], a.get("param")): a for a in r.acks[2:]}
    kp = [a for a in r.acks if a.get("param") == "kp"]
    assert kp[0]["ok"] and kp[0]["applied"] == 1.2
    assert not kp[1]["ok"] and kp[1]["reason"] == "out_of_range" and kp[1]["applied"] == 1.2
    lim = by[("set", "abs_max_rpm")]
    assert not lim["ok"] and lim["reason"] == "read_only" and lim["applied"] == 6000.0
    mode = by[("mode", None)]
    assert not mode["ok"] and mode["reason"] == "wrong_state"
    assert r.final_state == "Run"  # refused commands changed nothing; still flying


# Failures (T3.5, T3.6, T3.11) and the reset sequence (T3.2): the failure starts at 10 s,
# its cause is cleared at 11 s, the operator sends Reset/Start at 12 s.
FAILURES = [
    # scenario,        board in Fault within, cause in status
    ("camera_loss",    200.0, "no_height"),       # R3.5: no new real height for 200 ms
    ("bridged_only",   200.0, "no_height"),       # R3.6: bridged heights never reset the timer
    ("m1_fault",        20.0, "m1_fault"),        # R3.11
    ("estop",           20.0, "estop"),           # R3.11
    ("fan_state_lost", 110.0, "fan_state_lost"),  # R3.11: fan_state lost 100 ms
]


@pytest.mark.parametrize("scenario,limit_ms,cause", FAILURES)
def test_R3_11_hil_failure_puts_board_in_fault_and_reset_recovers(vboard, scenario, limit_ms, cause):
    r = _run(vboard, "--scenario", scenario, "--duration", "16", "--fault-at", "10", "--seed", "12",
             name=scenario)
    assert r.fault_after_ms is not None and r.fault_after_ms <= limit_ms, r
    assert r.off_after_loss_ms is not None and r.off_after_loss_ms <= limit_ms, r  # blower commanded off
    assert r.fault_cause == cause, r
    assert r.in_fault_until_reset is True  # Fault is never left without Reset (T3.2)
    assert r.restarted_at_s is not None and 12.0 <= r.restarted_at_s < 13.5, r.acks
    assert r.final_state == "Run"  # Reset, re-arm and Start brought it back


def test_R3_8_hil_step_30_to_50_cm(vboard):
    # T3.8: the step as M5 would send it (target_mm command), 1 mm noise.
    r = _run(vboard, "--scenario", "step", "--duration", "30", "--settle", "15", "--seed", "13")
    # the hold levels (500 -> 300 -> 500) come from the M4 stand-in as target_points
    assert r.targets_sent >= 30 * 29 and r.last_status["diag"]["targets"] >= 30 * 28
    assert not [a for a in r.acks if a.get("param") == "target_mm"]  # no operator target command
    assert r.final_state == "Run"
    assert r.overshoot_mm < 50.0, r      # overshoot below 5 cm
    assert r.settle_s <= 4.0, r          # settled within 4 s
    assert r.mean_err_mm <= 20.0, r      # then mean error <= 2 cm
    assert r.p2p_mm <= 30.0, r           # oscillation within 3 cm


def test_R3_13_control_panel_actions_drive_the_board(vboard):
    # The panel's actions (manual scenario) without a window: M4 hold level, M1 fault,
    # Reset/Start, camera loss. The level reaches the board as target_points.
    import queue

    q = queue.Queue()
    plan = [(4, ("target", 650.0)), (7, ("fault", "m1_fault", True)), (9, ("fault", "m1_fault", False)),
            (10, ("reset",)), (10.5, ("start",)), (16, ("fault", "camera_off", True)),
            (17, ("fault", "camera_off", False)), (18, ("reset",)), (18.5, ("start",)), (24, ("quit",))]
    seen = []

    def on_sample(s):
        seen.append((s["t"], s["state"], (s["status"] or {}).get("fault"), s["h"], s["board_target"]))
        while plan and s["t"] >= plan[0][0]:
            q.put(plan.pop(0)[1])

    args = hil_sim.parse_args(["--virtual", str(vboard), "--scenario", "manual", "--seed", "14"])
    r = hil_sim.run(args, on_sample=on_sample, control=q)

    def at(t):
        return min(seen, key=lambda x: abs(x[0] - t))

    assert at(6.9)[1] == "Run" and at(6.9)[4] == 650.0 and abs(at(6.9)[3] - 650) < 40  # level from M4
    assert at(7.5)[1] == "Fault" and at(7.5)[2] == "m1_fault"
    assert at(9.9)[1] == "Fault"                      # cause cleared, still Fault until Reset
    assert at(15.9)[1] == "Run"                       # Reset, re-arm, Start
    assert at(16.5)[1] == "Fault" and at(16.5)[2] == "no_height"
    assert r.final_state == "Run" and seen[-1][0] < 24.5  # flying again; "quit" ended the run
    assert not [a for a in r.acks if a.get("param") == "target_mm"]

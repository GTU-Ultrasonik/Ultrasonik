"""R3.13: the HIL simulator runs on Windows and Linux.

Builds standins/vboard/vboard.c (the firmware's m3_core + contract code behind a pipe) with
gcc and drives it with standins/hil/hil_sim.py exactly as it would drive the real board.
Results also go to reports/generated/hil_virtual_<os>.json for tests/run_all.py.
"""
from __future__ import annotations

import json
import os
import platform
import shutil
import subprocess
from pathlib import Path

import pytest

import hil_sim

ROOT = Path(__file__).resolve().parents[2]
REPORT_DIR = Path(os.environ.get("M3_HIL_REPORT_DIR", ROOT / "reports" / "generated"))
CONFIG = ROOT / "config" / "hil_config.example.json"
RESULTS: dict[str, dict] = {}


@pytest.fixture(scope="module")
def vboard() -> Path:
    gcc = shutil.which("gcc")
    assert gcc, "gcc not found: needed for the native tests and the virtual board"
    out = ROOT / ".pio" / "vboard" / ("vboard.exe" if platform.system() == "Windows" else "vboard")
    out.parent.mkdir(parents=True, exist_ok=True)
    core = ROOT / "src" / "core"
    srcs = [ROOT / "standins" / "vboard" / "vboard.c", ROOT / "standins" / "vboard" / "vboard_core.c",
            *sorted((core / "contract").glob("*.c")),
            *sorted((core / "m3_core").glob("*.c"))]
    cmd = [gcc, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
           f"-I{core / 'contract'}", f"-I{core / 'm3_core'}", *map(str, srcs), "-lm", "-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    yield out
    report = REPORT_DIR / f"hil_virtual_{platform.system().lower()}.json"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps(RESULTS, indent=2), encoding="utf-8")


def _run(vboard: Path, *argv: str, name: str | None = None):
    res = hil_sim.run(hil_sim.parse_args(["--virtual", str(vboard), "--config", str(CONFIG),
                                         "--output-dir", str(REPORT_DIR), *argv]))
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
    ("fan_state_lost", 100.0, "fan_state_lost"),  # R3.11: fan_state lost 100 ms
]


@pytest.mark.parametrize("scenario,limit_ms,cause", FAILURES)
def test_R3_11_hil_failure_puts_board_in_fault_and_reset_recovers(vboard, scenario, limit_ms, cause):
    r = _run(vboard, "--scenario", scenario, "--duration", "16", "--fault-at", "10", "--seed", "12",
             name=scenario)
    assert r.fault_after_ms is not None and r.fault_after_ms <= limit_ms, r
    assert r.off_after_loss_ms is not None and r.off_after_loss_ms <= limit_ms, r  # blower commanded off
    if cause == "no_height":
        assert r.last_real_to_fault_ms is not None and r.last_real_to_fault_ms <= limit_ms, r
        assert r.last_real_to_disable_ms is not None and r.last_real_to_disable_ms <= limit_ms, r
    elif cause == "fan_state_lost":
        assert r.last_fan_state_to_fault_ms is not None and r.last_fan_state_to_fault_ms <= limit_ms, r
        assert r.last_fan_state_to_disable_ms is not None and r.last_fan_state_to_disable_ms <= limit_ms, r
    assert r.fault_cause == cause, r
    assert r.pre_fault_running is True and r.disabled_command_zero is True and not r.unexpected_reenable, r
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


def test_R3_10_hil_game_scenario_script_plays_the_game_board(vboard):
    # Section 6.6: a script plays the game board. The same scenario and limits run on the
    # real board (run_board_hil.py, game_port on GPIO26/27).
    r = _run(vboard, "--scenario", "game", "--seed", "21")
    failed = [c["check"] for c in r.game["checks"] if not c["pass"]]
    assert not failed, (failed, r.game)
    assert r.final_state == "Idle"  # the hit stopped the blowers
    reasons = [(a["cmd"], a["reason"]) for a in r.acks]
    assert ("stop", "ok") in reasons and ("mode", "ok") in reasons, reasons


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

    args = hil_sim.parse_args(["--virtual", str(vboard), "--config", str(CONFIG),
                              "--output-dir", str(REPORT_DIR), "--scenario", "manual", "--seed", "14"])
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

def test_live_operator_ack_and_fault_recovery(vboard, tmp_path, monkeypatch):
    import queue
    monkeypatch.syspath_prepend(str(ROOT / "verification_ui"))
    from parameters import Bridge

    bridge = Bridge(tmp_path / "ack.log")
    monkeypatch.setattr(hil_sim, "Operator", bridge.attach(hil_sim.Operator))
    control = queue.Queue()
    faults = [
        (9, "camera_off", "no_height"),
        (16, "bridged", "no_height"),
        (23, "m1_fault", "m1_fault"),
        (30, "estop", "estop"),
        (37, "fan_state_off", "fan_state_lost"),
    ]
    actions = [(0.5, ("reset",)), (1.2, ("start",)), (3, ("stop",)), (3.8, ("start",)),
               (5, ("target", 600.0)), (6, ("parameter", "kp", 2.2)),
               (6.3, ("parameter", "kp", 999.0)), (6.6, ("parameter", "abs_max_rpm", 6000.0))]
    for when, fault, _ in faults:
        actions.extend([(when, ("fault", fault, True)), (when + 0.9, ("fault", fault, False)),
                        (when + 2, ("reset",)), (when + 2.9, ("start",))])
    samples = []

    def observe(sample):
        samples.append(sample)
        while actions and sample["t"] >= actions[0][0]:
            _, action = actions.pop(0)
            if action[0] == "parameter":
                bridge.requests.put(action[1:])
            else:
                control.put(action)

    args = hil_sim.parse_args(["--virtual", str(vboard), "--config", str(CONFIG), "--output-dir", str(tmp_path),
                              "--scenario", "manual", "--manual-start", "--duration", "43", "--seed", "22"])
    result = hil_sim.run(args, on_sample=observe, control=control)

    def at(time):
        return min(samples, key=lambda sample: abs(sample["t"] - time))

    assert at(0.4)["state"] == "Fault"
    assert at(1.9)["state"] == "Run" and at(3.4)["state"] == "Idle"
    assert at(4.5)["state"] == "Run"
    assert at(7.5)["board_target"] == 600.0
    for when, _, cause in faults:
        fault = at(when + 0.6)
        assert fault["state"] == "Fault" and fault["rpm_cmd"] == 0 and fault["status"]["fault"] == cause
        assert all(sample["state"] == "Fault" for sample in samples if when + 0.9 < sample["t"] < when + 2)
        assert at(when + 4.2)["state"] == "Run"
    verdicts = [row for line in bridge.path.read_text(encoding="utf-8").splitlines()
                if (row := json.loads(line))["kind"] == "ack"]
    assert [(a["param"], a["ok"], a["reason"], a["applied"]) for a in verdicts] == [
        ("kp", True, "ok", 2.2), ("kp", False, "out_of_range", 2.2), ("abs_max_rpm", False, "read_only", 6000.0),
    ]
    assert result.final_state == "Run"


def test_live_demo_switches_wave_to_hold_and_stops(vboard, tmp_path, monkeypatch):
    import queue

    monkeypatch.syspath_prepend(str(ROOT / "verification_ui"))
    from live_demo import DemoSession

    demo = DemoSession()
    controls = queue.Queue()
    plan = [
        (0.2, controls, ("reset",)),
        (0.6, demo.actions, ("mode", "wave")),
        (0.8, demo.actions, ("wave", None)),
        (1.0, controls, ("start",)),
        (4.0, controls, ("stop",)),
        (4.3, demo.actions, ("mode", "hold")),
        (4.6, controls, ("start",)),
        (7.0, controls, ("target", 450.0)),
        (10.0, controls, ("stop",)),
    ]
    samples = []

    def collect(sample):
        samples.append(sample)
        while plan and sample["t"] >= plan[0][0]:
            _, destination, action = plan.pop(0)
            destination.put(action)

    args = hil_sim.parse_args([
        "--virtual", str(vboard), "--config", str(CONFIG), "--output-dir", str(tmp_path),
        "--scenario", "manual", "--manual-start", "--duration", "11", "--seed", "21",
    ])
    hil_sim.run(args, collect, controls, operator_factory=demo.operator(hil_sim.Operator),
                hold_targets_factory=demo.targets())

    def at(t):
        return min(samples, key=lambda sample: abs(sample["t"] - t))

    assert at(2.5)["state"] == "Run"
    assert at(2.5)["status"]["mode"] == "wave"
    assert at(2.5)["board_target"] > 550
    assert at(9.0)["state"] == "Run"
    assert at(9.0)["status"]["mode"] == "hold"
    assert at(9.0)["board_target"] == 450.0
    assert at(10.2)["state"] == "Idle"
    assert at(10.2)["rpm_cmd"] == 0


def test_m5_can_set_height_and_stop_in_hold(vboard, tmp_path):
    class M5Operator(hil_sim.Operator):
        def __init__(self, rng):
            super().__init__(rng)
            self.schedule(2.0, "set", param="target_mm", value=450)
            self.schedule(7.0, "stop")

    args = hil_sim.parse_args([
        "--virtual", str(vboard), "--config", str(CONFIG), "--output-dir", str(tmp_path),
        "--scenario", "hold", "--duration", "8", "--seed", "21",
    ])
    samples = []
    result = hil_sim.run(args, on_sample=samples.append, operator_factory=M5Operator)

    height_ack, = [ack for ack in result.acks if ack["cmd"] == "set"]
    stop_ack, = [ack for ack in result.acks if ack["cmd"] == "stop"]
    assert height_ack["ok"] and height_ack["applied"] == 450
    assert stop_ack["ok"]

    tracking = next(sample for sample in samples if sample["t"] >= 6.8)
    assert tracking["status"]["mode"] == "hold" and tracking["state"] == "Run"
    assert tracking["status"]["target_mm"] == 450
    assert tracking["status"]["h_used_mm"] == pytest.approx(450, abs=35)

    stopped = samples[-1]
    assert stopped["state"] == "Idle" and stopped["rpm_cmd"] == 0


def test_game_board_binary_integration(vboard):
    import io
    import struct

    ct = hil_sim.ct
    records = bytearray()

    def send(kind, now, data=b""):
        records.extend(
            struct.pack("<BIH", kind, now, len(data))
        )
        records.extend(data)

    def command(now, request_id, cmd, **extra):
        msg = {
            "type": "command",
            "src": "m5",
            "session": 1,
            "t": now,
            "request_id": request_id,
            "cmd": cmd,
            **extra
        }

        send(2, now, json.dumps(msg).encode())

    def height(now, seq, mm):
        payload = ct.pack(
            ct.HEIGHT,
            mm, mm, 0,
            ct.HFLAG_RAW_VALID | ct.HFLAG_FILT_VALID,
            seq,
            now * 1000,
            600
        )

        send(
            0, now,
            ct.encode_frame(ct.HEIGHT, 2, seq, payload)
        )

    # 1. Initial snapshot: no valid height.
    send(5, 0)

    # 2. Simulated M2 and M1 inputs.
    height(1, 1, 520)

    fan_payload = ct.pack(
        ct.FAN_STATE,
        0, 0, 0,
        ct.M1_ARMED, 0, 0
    )

    send(
        1, 2,
        ct.encode_frame(
            ct.FAN_STATE, 3, 1, fan_payload
        )
    )

    # 3. Start game mode through normal commands.
    command(3, 1, "mode", mode="game")
    command(4, 2, "reset")
    send(3, 5)

    command(6, 3, "start")
    height(20, 2, 520)

    # Read game_in while running.
    send(5, 20)

    # 4. Build a zone game game_out (contract 1.1.0): zone 5, in zone, playing, knob 1000.
    payload = ct.pack(
        ct.GAME_OUT,
        5, 1, 2, 55, 1000
    )

    good_frame = ct.encode_frame(
        ct.GAME_OUT, 9, 1, payload
    )

    # Corrupt the CRC.
    bad_frame = bytearray(good_frame)
    bad_frame[-1] ^= 0x01

    send(4, 21, bad_frame)
    send(5, 21)

    # 5. Send the valid frame.
    send(4, 22, good_frame)
    send(5, 22)

    # Control tick: observe fan command and status.
    send(3, 40)

    result = subprocess.run(
        [str(vboard)],
        input=bytes(records),
        capture_output=True,
        timeout=10
    )

    assert result.returncode == 0, result.stderr

    stream = io.BytesIO(result.stdout)

    def read_exact(n):
        data = stream.read(n)
        assert len(data) == n
        return data

    def read_block():
        length, = struct.unpack("<H", read_exact(2))
        return read_exact(length)

    def read_game():
        frames = ct.Decoder().feed(read_block())

        assert len(frames) == 1
        assert frames[0].type == ct.GAME_IN

        return ct.unpack(
            ct.GAME_IN,
            frames[0].payload
        )

    def read_tick():
        fan_frames = ct.Decoder().feed(read_block())
        state, stuck = struct.unpack("BB", read_exact(2))

        messages = [
            json.loads(line)
            for line in read_block().splitlines()
        ]

        return fan_frames, state, messages

    # 6. Verify outputs.
    initial = read_game()

    assert initial[0] == -32768
    assert initial[3] == 0

    read_tick()

    running = read_game()

    assert running[0] == 520
    assert running[3] == 1

    after_bad_crc = read_game()

    assert after_bad_crc[3] == 1

    after_good = read_game()

    assert after_good[3] == 1  # no hit any more: the game board cannot stop the blowers

    fan_frames, state, messages = read_tick()

    status = next(
        m for m in messages
        if m["type"] == "status"
    )

    assert status["state"] in ("launch", "run")
    assert status["game_phase"] == 2
    assert status["game_score"] == 55

    assert fan_frames

    rpm, top, flags = ct.unpack(
        ct.FAN_CMD,
        fan_frames[-1].payload
    )

    assert flags & ct.FCMD_ENABLE

    assert stream.read() == b""

def test_fan_config_binary_integration(vboard):
    import io
    import struct

    ct = hil_sim.ct
    records = bytearray()

    def send(kind, now, data=b""):
        records.extend(
            struct.pack("<BIH", kind, now, len(data))
        )
        records.extend(data)

    values = (1234, 567, 2500, 800)
    payload = ct.pack(ct.FAN_CONFIG, *values)

    # Attempt configuration in Fault: rejected.
    send(6, 0, payload)

    # Simulated camera measurement.
    height = ct.pack(
        ct.HEIGHT,
        520, 520, 0,
        ct.HFLAG_RAW_VALID | ct.HFLAG_FILT_VALID,
        1, 1000, 600
    )

    send(
        0, 1,
        ct.encode_frame(ct.HEIGHT, 2, 1, height)
    )

    # M1 reports Armed.
    fan_state = ct.pack(
        ct.FAN_STATE,
        0, 0, 0, ct.M1_ARMED, 0, 0
    )

    send(
        1, 2,
        ct.encode_frame(ct.FAN_STATE, 3, 1, fan_state)
    )

    # Reset controller.
    reset = {
        "type": "command",
        "src": "m5",
        "session": 1,
        "t": 3,
        "request_id": 1,
        "cmd": "reset"
    }

    send(2, 3, json.dumps(reset).encode())

    # Controller enters Idle.
    send(3, 5)

    # Valid configuration.
    send(6, 6, payload)
    send(3, 7)

    # Identical configuration: must not resend.
    send(6, 8, payload)
    send(3, 15)

    # Invalid power limit: must not transmit.
    invalid = ct.pack(
        ct.FAN_CONFIG,
        1234, 567, 2500, 901
    )

    send(6, 16, invalid)
    send(3, 25)

    result = subprocess.run(
        [str(vboard)],
        input=bytes(records),
        capture_output=True,
        timeout=10
    )

    assert result.returncode == 0, result.stderr

    stream = io.BytesIO(result.stdout)

    def read_exact(n):
        data = stream.read(n)
        assert len(data) == n
        return data

    def read_block():
        length, = struct.unpack(
            "<H", read_exact(2)
        )
        return read_exact(length)

    def read_tick():
        frames = ct.Decoder().feed(read_block())

        read_exact(2)  # FSM state and stuck flag
        read_block()   # UDP messages

        return frames

    # No config from Fault.
    initial = read_tick()

    assert not any(
        f.type == ct.FAN_CONFIG for f in initial
    )

    # One valid configuration received.
    frames = read_tick()

    configs = [
        f for f in frames
        if f.type == ct.FAN_CONFIG
    ]

    assert len(configs) == 1

    received = ct.unpack(
        ct.FAN_CONFIG,
        configs[0].payload
    )

    assert received == values

    # Duplicate not transmitted.
    duplicate = read_tick()

    assert not any(
        f.type == ct.FAN_CONFIG for f in duplicate
    )

    # Invalid configuration not transmitted.
    rejected = read_tick()

    assert not any(
        f.type == ct.FAN_CONFIG for f in rejected
    )

    assert stream.read() == b""

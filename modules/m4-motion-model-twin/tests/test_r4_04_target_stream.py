"""R4.4: targets are sent steadily and far enough ahead.

The real trajectory program runs as its own process, started through its script. The local
receiver (``scripts/local_receiver.py``) plays the control board as another process and logs
every ``target_points`` message with its receive time. Settings are changed while the stream
runs, as an operator would. The first second of the stream is left out (start-up), and the
recording is cut to the test duration.

Duration: 10 minutes in the ``full`` profile (the documented test), 20 seconds in the
``quick`` profile.
"""

from __future__ import annotations

import json
import subprocess
import time

import matplotlib.pyplot as plt
import numpy as np
from helpers import free_udp_port, script_command, wait_until_bound, write_test_config

from ultrasonik_m4 import wire
from ultrasonik_m4.standins import CommandSender, UdpRecorder, analyse_target_stream

GAP_LIMIT_MS = 50.0
# The local receiver runs this much longer than the test, so it covers the whole stream.
RECEIVER_EXTRA_S = 10.0
REACH_MS = 200
LIVE_CHANGES = [
    (wire.PARAM_FREQUENCY, 0.25),
    (wire.PARAM_MODE, wire.MODE_SINE),
    (wire.PARAM_UPPER_AMPLITUDE, 140.0),
    (wire.PARAM_CENTRE, 560.0),
    (wire.PARAM_MODE, wire.MODE_ASYMMETRIC),
    (wire.PARAM_RISE_FALL_RATIO, 0.5),
    (wire.PARAM_FREQUENCY, 0.15),
    (wire.PARAM_MODE, wire.MODE_HOLD),
]


def read_receiver_log(path, duration_s: float) -> list[tuple[int, bytes]]:
    """Records of the local receiver's log, without the first second, cut to the duration."""
    records: list[tuple[int, bytes]] = []
    with path.open("r", encoding="utf-8") as handle:
        for line in handle:
            message = json.loads(line)
            received_ns = message.pop("received_ns")
            records.append((received_ns, json.dumps(message).encode("utf-8")))
    begin_ns = records[0][0] + 1_000_000_000
    end_ns = begin_ns + int(duration_s * 1e9)
    return [record for record in records if begin_ns <= record[0] <= end_ns]


def record_stream(tmp_path, duration_s: float):
    control_board_port = free_udp_port()
    receiver_log = tmp_path / "received.jsonl"
    with UdpRecorder() as gateway:
        command_port = free_udp_port()
        config_file = write_test_config(
            tmp_path,
            trajectory_port=command_port,
            control_board_port=control_board_port,
            gateway_port=gateway.port,
        )
        receiver = subprocess.Popen(
            script_command(
                "local_receiver.py",
                "--config",
                config_file,
                "--duration",
                duration_s + RECEIVER_EXTRA_S,
                "--log",
                receiver_log,
                "--quiet",
            ),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        process = None
        sender = CommandSender(("127.0.0.1", command_port), gateway)
        try:
            assert wait_until_bound(control_board_port), "the local receiver did not start"
            process = subprocess.Popen(
                script_command(
                    "run_trajectory.py", "--config", config_file, "--duration", duration_s + 4.0
                ),
                stderr=subprocess.PIPE,
            )
            assert wait_until_bound(command_port), "the trajectory program did not start"
            time.sleep(1.0)
            started = time.monotonic()
            pause = duration_s / (len(LIVE_CHANGES) + 1)
            acks = []
            for index, (parameter, value) in enumerate(LIVE_CHANGES, start=1):
                time.sleep(max(0.0, started + index * pause - time.monotonic()))
                acks.append(sender.send(parameter, value))
            _, log = process.communicate(timeout=duration_s + 60.0)
        finally:
            sender.close()
            if process is not None and process.poll() is None:
                process.terminate()
                process.communicate(timeout=10)
            # The receiver stops by itself after its duration and then writes its log.
            _, receiver_errors = receiver.communicate(timeout=duration_s + RECEIVER_EXTRA_S + 60)
    assert receiver_log.is_file(), f"the local receiver wrote no log: {receiver_errors!r}"
    records = read_receiver_log(receiver_log, duration_s)
    return records, acks, log.decode("utf-8", errors="replace")


def consistency_and_steps(records) -> tuple[float, float]:
    """Checks the targets of all messages against each other.

    Returns (largest disagreement between two messages about the same moment in mm,
    largest height change between two targets at most 1 ms apart in mm).
    """
    by_time: dict[int, list[float]] = {}
    for _, datagram in records:
        message = wire.target_points_from(wire.parse(datagram))
        for point in message.points:
            by_time.setdefault(point.t_ms, []).append(point.height_mm)
    disagreement = max(max(values) - min(values) for values in by_time.values())
    times = np.array(sorted(by_time))
    heights = np.array([by_time[t][0] for t in times])
    close = np.diff(times) <= 1
    step = float(np.max(np.abs(np.diff(heights))[close])) if close.any() else 0.0
    return float(disagreement), step


def test_target_stream(tmp_path, profile, requirement_log, plot_dir):
    duration_s = 600.0 if profile == "full" else 20.0
    attempts = 1 if profile == "full" else 2
    for attempt in range(1, attempts + 1):
        folder = tmp_path / f"attempt{attempt}"
        folder.mkdir()
        records, acks, log = record_stream(folder, duration_s)
        stats = analyse_target_stream(records)
        assert stats.duration_s >= duration_s - 1.0, "the recording is shorter than the test"
        steady = (
            abs(stats.mean_rate_hz - 30.0) <= 0.1
            and 29 <= stats.lowest_second_count
            and stats.highest_second_count <= 31
        )
        far_enough = stats.shortest_reach_ms >= REACH_MS
        no_gap = stats.largest_gap_ms <= GAP_LIMIT_MS
        if steady and far_enough and no_gap:
            break

    disagreement, step = consistency_and_steps(records)

    arrivals = np.array([received for received, _ in records], dtype=np.int64)
    gaps_ms = np.diff(arrivals) / 1e6
    figure, axis = plt.subplots(figsize=(9, 3.2))
    axis.plot((arrivals[1:] - arrivals[0]) / 1e9, gaps_ms, linewidth=0.6, color="tab:blue")
    axis.axhline(GAP_LIMIT_MS, color="tab:red", linestyle="--", linewidth=1, label="limit 50 ms")
    axis.axhline(1000.0 / 30.0, color="0.5", linestyle=":", linewidth=1, label="33.3 ms")
    axis.set_xlabel("time (s)")
    axis.set_ylabel("time between two messages (ms)")
    axis.set_ylim(0, 60)
    axis.set_title(
        f"target_points received by the local receiver, {stats.duration_s:.0f} s", fontsize=10
    )
    axis.legend(fontsize=8, loc="lower right")
    axis.grid(alpha=0.3)
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_04_target_stream.png", dpi=110)
    plt.close(figure)

    note = "" if profile == "full" else "quick profile: 20 s instead of the documented 10 min"
    if attempt > 1:
        note += f"; attempt {attempt}"
    requirement_log.record(
        "R4.4",
        f"Trajectory program and local receiver as their own processes, {stats.duration_s:.0f} s, "
        f"{len(LIVE_CHANGES)} setting changes during the run",
        "30 messages a second (mean 30.0 +/- 0.1, every second 29 to 31); every message "
        f"reaches >= {REACH_MS} ms ahead; no gap above {GAP_LIMIT_MS:g} ms",
        f"{stats.messages} messages, mean {stats.mean_rate_hz:.2f} per second "
        f"(per second {stats.lowest_second_count} to {stats.highest_second_count}); "
        f"reach {stats.shortest_reach_ms} to {stats.longest_reach_ms} ms; "
        f"largest gap {stats.largest_gap_ms:.1f} ms ({stats.gaps_above_40_ms} of "
        f"{stats.messages - 1} gaps above 40 ms; largest gap between the sender's time "
        f"stamps {stats.largest_send_gap_ms:.0f} ms)",
        steady and far_enough and no_gap,
        note=note,
        plot="r4_04_target_stream.png",
    )
    requirement_log.record(
        "R4.2",
        "The same recording: targets of overlapping messages compared with each other",
        "messages never disagree about a moment (<= 0.01 mm); no step above 2 mm between "
        "targets 1 ms apart",
        f"largest disagreement {disagreement:.3f} mm; largest step {step:.3f} mm",
        disagreement <= 0.0101 and step <= 2.0,
    )

    assert all(ack is not None and ack.accepted for ack in acks), acks
    assert stats.invalid == 0 and stats.sessions == 1
    assert steady, (stats, log)
    assert far_enough, stats
    assert no_gap, stats
    assert disagreement <= 0.0101 and step <= 2.0

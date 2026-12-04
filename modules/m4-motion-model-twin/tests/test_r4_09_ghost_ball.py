"""R4.9: the ghost ball follows the model.

A session file is replayed into the model program: the ``status`` messages of the session
are sent to the running program at their original timing, and a UDP logger on the gateway
port records every ``model_height`` it sends. The same messages are then given to the
offline predictor. Both results must agree within 1 mm, and the program must send at 30 Hz.

Duration: the whole session in the ``full`` profile, its first 22 seconds in ``quick``.

That comparison shows the program computes what the offline code computes, but both use the
same ``GhostPredictor``. The tests under "The ghost ball against the true ball" check the
predictor itself independently: in a simulated session whose ghost model is the simulated
plant, the ghost ball must lie on the true ball (not the measured one), also right after a
restart in the middle of a wave.
"""

from __future__ import annotations

import time

import matplotlib.pyplot as plt
import numpy as np
from helpers import finish, free_udp_port, start_script, wait_until_bound, write_test_config

from ultrasonik_m4 import wire
from ultrasonik_m4.ghost import GhostPredictor, predict_offline, velocity_from_heights
from ultrasonik_m4.model import BallState
from ultrasonik_m4.model_file import load_model_file
from ultrasonik_m4.session import read_session
from ultrasonik_m4.simulation import Change, simulate_closed_loop
from ultrasonik_m4.standins import StatusPlayer, UdpRecorder
from ultrasonik_m4.synthetic import SYNTHETIC_RIG

LIMIT_MM = 1.0
QUICK_S = 22.0
# The ghost ball against the true ball when the ghost model is the plant: the status
# messages round speeds and heights to whole numbers and come only every 33 ms, so a
# millimetre or two of difference remains.
TRUTH_LIMIT_MM = 2.0
# Right after a restart in the middle of a wave (velocity taken from recent heights).
RESTART_LIMIT_MM = 5.0


def status(
    t_ms: int,
    state: str = wire.STATE_RUN,
    height: float | None = 500.0,
    rpm: float = 3000.0,
    top_power: float = 0.0,
    session: int = 1,
) -> wire.Status:
    return wire.status_from(
        wire.status_dict(
            session,
            t_ms,
            state=state,
            mode=wire.MODE_HOLD,
            target_mm=500.0,
            height_mm=height,
            bottom_rpm=rpm,
            bottom_power=500.0,
            top_power=top_power,
        )
    )


def predictor(config, model) -> GhostPredictor:
    return GhostPredictor(model, config.ghost, config.rig)


# --- The predictor's rules ----------------------------------------------------------------


def test_no_ghost_ball_while_idle_or_in_fault(config, synthetic):
    ghost = predictor(config, synthetic.fit.parameters)
    assert ghost.update(status(0, wire.STATE_IDLE, height=20.0, rpm=0.0)) is None
    assert ghost.update(status(33, wire.STATE_RUN)) == 500.0
    assert ghost.update(status(66, wire.STATE_FAULT)) is None
    assert ghost.update(status(100, wire.STATE_IDLE)) is None


def test_reset_to_the_measured_height_at_every_start(config, synthetic):
    ghost = predictor(config, synthetic.fit.parameters)
    hover = synthetic.fit.parameters.hover_rpm
    ghost.update(status(0, wire.STATE_IDLE, height=20.0, rpm=0.0))
    assert ghost.update(status(33, wire.STATE_LAUNCH, height=20.0, rpm=hover)) == 20.0
    assert ghost.restarts == 1
    for step in range(2, 30):
        ghost.update(status(33 * step, wire.STATE_RUN, height=400.0, rpm=hover))
    ghost.update(status(1000, wire.STATE_IDLE, height=20.0, rpm=0.0))
    assert ghost.update(status(1033, wire.STATE_LAUNCH, height=25.0, rpm=hover)) == 25.0


def test_reset_when_the_gap_exceeds_ten_centimetres(config, synthetic):
    model = synthetic.fit.parameters
    ghost = predictor(config, model)
    hover = model.hover_rpm
    assert ghost.update(status(0, height=500.0, rpm=hover)) == 500.0
    # The blower holds the hover speed, so the model ball stays at 500 mm.
    near = ghost.update(status(33, height=590.0, rpm=hover))
    assert abs(near - 500.0) < 1.0 and ghost.restarts == 1
    # The measured ball is now more than 100 mm away: the ghost ball jumps to it.
    assert ghost.update(status(66, height=601.0, rpm=hover)) == 601.0
    assert ghost.restarts == 2


def test_restart_after_silence_or_new_session(config, synthetic):
    model = synthetic.fit.parameters
    ghost = predictor(config, model)
    ghost.update(status(0, height=500.0, rpm=model.hover_rpm * 1.05))
    moved = ghost.update(status(33, height=500.0, rpm=model.hover_rpm * 1.05))
    assert moved > 500.0
    # Silence longer than restart_after_s: the prediction starts again from the measurement.
    assert ghost.update(status(33 + 600, height=480.0, rpm=model.hover_rpm)) == 480.0
    # The control board restarted (new session id, time counted from zero again).
    assert ghost.update(status(5, height=450.0, rpm=model.hover_rpm, session=2)) == 450.0


def test_old_or_repeated_messages_are_ignored(config, synthetic):
    model = synthetic.fit.parameters
    ghost = predictor(config, model)
    ghost.update(status(100, height=500.0, rpm=model.hover_rpm * 1.05))
    first = ghost.update(status(133, height=500.0, rpm=model.hover_rpm * 1.05))
    assert ghost.update(status(133, height=500.0, rpm=model.hover_rpm * 1.05)) is None
    assert ghost.update(status(90, height=500.0, rpm=model.hover_rpm * 1.05)) is None
    second = ghost.update(status(166, height=500.0, rpm=model.hover_rpm * 1.05))
    assert second > first


def test_ghost_ball_stays_between_the_grilles(config, synthetic):
    model = synthetic.fit.parameters
    ghost = predictor(config, model)
    height = None
    for step in range(90):
        # Measured height unknown, blower far above hover: only the top grille stops the ball.
        height = ghost.update(
            status(33 * step, height=900.0 if step == 0 else None, rpm=model.bottom_max_rpm)
        )
    assert height == config.rig.ball_ceiling_mm


# --- The requirement: session file replayed into the model program ------------------------


def replay(tmp_path, synthetic, statuses):
    with UdpRecorder() as gateway:
        model_port = free_udp_port()
        config_file = write_test_config(
            tmp_path,
            model_file=synthetic.model_file,
            model_port=model_port,
            gateway_port=gateway.port,
        )
        span_s = (statuses[-1][0] - statuses[0][0]) / 1000.0
        process = start_script("run_model.py", "--config", config_file, "--duration", span_s + 12.0)
        try:
            assert wait_until_bound(model_port), "the model program did not start"
            time.sleep(0.2)
            played = StatusPlayer(statuses, ("127.0.0.1", model_port)).play()
            time.sleep(0.4)
            received = gateway.messages(wire.TYPE_MODEL_HEIGHT)
        finally:
            process.terminate()
            log = finish(process)
    return played, received, log


def test_replayed_session_matches_offline_prediction(
    tmp_path, synthetic, config, profile, requirement_log, plot_dir
):
    statuses = [
        (received, message)
        for received, message in read_session(synthetic.session_file)
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS
    ]
    if profile != "full":
        first = statuses[0][0]
        statuses = [item for item in statuses if item[0] - first <= QUICK_S * 1000.0]

    model = load_model_file(synthetic.model_file)
    offline_all = predict_offline(
        model, config.ghost, config.rig, [wire.status_from(message) for _, message in statuses]
    )
    offline = np.array([height for height in offline_all if height is not None])
    assert len(offline) > 300

    attempts = 1 if profile == "full" else 2
    for attempt in range(1, attempts + 1):
        folder = tmp_path / f"attempt{attempt}"
        folder.mkdir()
        played, received, log = replay(folder, synthetic, statuses)
        live = np.array([wire.model_height_from(message).height_mm for _, message in received])
        complete = played == len(statuses) and len(live) == len(offline)
        if complete:
            difference = float(np.max(np.abs(live - offline)))
            arrivals = np.array([moment for moment, _ in received], dtype=np.int64)
            seconds = (arrivals - arrivals[0]) / 1e9
            duration = float(seconds[-1])
            mean_rate = (len(arrivals) - 1) / duration
            shifted = seconds + 0.5 / 30.0
            counts = np.histogram(shifted, bins=np.arange(0, int(np.floor(shifted[-1])) + 1))[0]
            steady = abs(mean_rate - 30.0) <= 0.1 and counts.min() >= 29 and counts.max() <= 31
            if difference <= LIMIT_MM and steady:
                break
    assert complete, f"{len(live)} model_height for {len(offline)} predictions\n{log}"

    measured = np.array(
        [
            np.nan if message[wire.KEY_HEIGHT_USED] is None else message[wire.KEY_HEIGHT_USED]
            for (_, message), height in zip(statuses, offline_all, strict=True)
            if height is not None
        ],
        dtype=float,
    )
    figure, (upper, lower) = plt.subplots(2, 1, figsize=(9, 5.4), sharex=True)
    upper.plot(seconds, measured, color="0.5", linewidth=1, label="measured ball (status)")
    upper.plot(seconds, live, color="tab:orange", linewidth=1, label="ghost ball (model_height)")
    upper.set_ylabel("height (mm)")
    upper.set_title("Session replayed into the model program", fontsize=10)
    upper.legend(fontsize=8)
    lower.plot(seconds, live - offline, color="tab:blue", linewidth=0.8)
    lower.axhline(LIMIT_MM, color="tab:red", linestyle="--", linewidth=1)
    lower.axhline(-LIMIT_MM, color="tab:red", linestyle="--", linewidth=1)
    lower.set_ylabel("model_height - offline result (mm)")
    lower.set_xlabel("time (s)")
    lower.set_ylim(-1.5, 1.5)
    for axis in (upper, lower):
        axis.grid(alpha=0.3)
    figure.tight_layout()
    figure.savefig(plot_dir / "r4_09_ghost_ball.png", dpi=110)
    plt.close(figure)

    note = "" if profile == "full" else f"quick profile: first {QUICK_S:g} s of the session"
    if attempt > 1:
        note += f"; attempt {attempt}"
    requirement_log.record(
        "R4.9",
        f"Session file replayed into the model program ({played} status messages, "
        f"{duration:.0f} s of flight); model_height logged on the gateway port and compared "
        "with the offline Python result",
        f"every model_height within {LIMIT_MM:g} mm of the offline result; sent at 30 Hz "
        "(mean 30.0 +/- 0.1 per second, every second 29 to 31)",
        f"{len(live)} model_height; largest difference {difference:.2f} mm; mean "
        f"{mean_rate:.2f} per second (per second {counts.min()} to {counts.max()})",
        difference <= LIMIT_MM and steady,
        note=note,
        plot="r4_09_ghost_ball.png",
    )
    assert difference <= LIMIT_MM
    assert steady, (mean_rate, counts.min(), counts.max())


# --- The ghost ball against the true ball --------------------------------------------------


def _truth_session(config, mode: str, **settings):
    changes = [Change(2.0, wire.PARAM_MODE, mode)]
    changes += [Change(2.0, name, value) for name, value in settings.items()]
    return simulate_closed_loop(
        config,
        SYNTHETIC_RIG,
        SYNTHETIC_RIG,
        24.0,
        changes=changes,
        start_on_grille=True,
        record_session=True,
        ghost_model=SYNTHETIC_RIG,
    )


def _true_height_at(result, board_t_ms: int, offset_ms: int = 5000) -> float:
    index = int(round((board_t_ms - offset_ms) / 1000.0 * 60.0))
    return float(result.height_mm[index])


def test_ghost_ball_lies_on_the_true_ball(config):
    """With the plant's own model, the ghost ball follows the simulated ball."""
    for mode, settings in (
        (wire.MODE_HOLD, {}),
        (wire.MODE_SINE, {wire.PARAM_FREQUENCY: 0.3}),
        (
            wire.MODE_ASYMMETRIC,
            {
                wire.PARAM_FREQUENCY: 0.2,
                wire.PARAM_RISE_FALL_RATIO: 0.3,
                wire.PARAM_TOP_ASSIST: 1000,
            },
        ),
    ):
        result = _truth_session(config, mode, **settings)
        gaps = [
            message[wire.KEY_MODEL_HEIGHT] - _true_height_at(result, message[wire.KEY_T] + 5000)
            for _, message in result.session_lines
            if message[wire.KEY_TYPE] == wire.TYPE_MODEL_HEIGHT
        ]
        assert len(gaps) > 500, mode
        worst = float(np.max(np.abs(gaps)))
        assert worst <= TRUTH_LIMIT_MM, f"{mode}: ghost ball {worst:.2f} mm from the true ball"


def test_restart_in_the_middle_of_a_wave_keeps_the_ball_moving(config):
    """After a restart the ghost ball starts with the measured velocity, not at rest."""
    result = _truth_session(config, wire.MODE_SINE, **{wire.PARAM_FREQUENCY: 0.3})
    statuses = [
        wire.status_from(message)
        for _, message in result.session_lines
        if message[wire.KEY_TYPE] == wire.TYPE_STATUS
    ]
    ghost = GhostPredictor(SYNTHETIC_RIG, config.ghost, config.rig)
    after_restart: list[float] = []
    restarts_before = 0
    for index, message in enumerate(statuses):
        forced = index > 150 and index % 40 == 0 and ghost._ball is not None
        if forced:
            # Push the prediction far away so this status restarts it (gap above 10 cm).
            ball = ghost._ball
            ghost._ball = BallState(ball.height_mm + 300.0, ball.velocity_mm_s, ball.top_effect)
            restarts_before = ghost.restarts
        predicted = ghost.update(message)
        if forced:
            assert ghost.restarts == restarts_before + 1
        if index > 150 and 1 <= (index - 150) % 40 <= 10 and predicted is not None:
            after_restart.append(abs(predicted - _true_height_at(result, message.header.t_ms)))
    assert len(after_restart) > 50
    worst = max(after_restart)
    assert worst <= RESTART_LIMIT_MM, f"{worst:.1f} mm from the true ball after a restart"


def test_velocity_from_heights():
    assert velocity_from_heights([]) == 0.0
    assert velocity_from_heights([(0, 500.0), (33, 510.0)]) == 0.0  # too few samples
    rising = [(t, 500.0 + 0.2 * t) for t in (0, 33, 66, 100, 133)]
    assert abs(velocity_from_heights(rising) - 200.0) < 1e-9
    assert velocity_from_heights([(5, 500.0)] * 4) == 0.0

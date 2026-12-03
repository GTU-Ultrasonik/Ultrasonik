"""Closed-loop simulation used by the stand-alone tests of M4.

It stands in for the rest of the rig: a simple height controller plays the control
firmware (the equations of Section 6.3), ``PlantSimulator`` plays the blowers and the ball,
and the camera is a height reading once per frame with optional noise.

The simulation serves two purposes:

- R4.7: run a wave on the model with and without feed-forward and compare the tracking error.
- Synthetic session files: the same run written as the messages a gateway would log
  (``height``, ``status`` and ``model_height``), for the ghost-ball tests and the twin.
"""

from __future__ import annotations

from collections.abc import Sequence
from dataclasses import dataclass, field
from typing import Any

import numpy as np

from . import wire
from .config import M4Config
from .ghost import GhostPredictor
from .model import ModelParameters, PlantSimulator
from .trajectory import Decision, TrajectoryGenerator
from .zone_game import HIGHEST_STRIP_MM, LOWEST_STRIP_MM, SimulatedPlayer, ZoneGame


@dataclass(frozen=True)
class ControllerGains:
    """Gains of the stand-in height controller (blower speed in rpm, height in mm)."""

    kp: float = 8.0
    ki: float = 6.0
    kd: float = 0.6
    integral_limit_rpm: float = 600.0


@dataclass(frozen=True)
class Change:
    """One setting change requested during a simulated run."""

    time_s: float
    parameter: str
    value: Any


@dataclass
class SimulationResult:
    time_s: np.ndarray
    target_mm: np.ndarray
    height_mm: np.ndarray
    bottom_rpm: np.ndarray
    wanted_rpm: np.ndarray
    feed_forward_rpm: np.ndarray
    assist_level: np.ndarray
    game_active: np.ndarray = field(default_factory=lambda: np.zeros(0, dtype=bool))
    refused: list[tuple[Change, str]] = field(default_factory=list)
    decisions: list[tuple[Change, Decision]] = field(default_factory=list)
    session_lines: list[tuple[int, dict[str, Any]]] = field(default_factory=list)

    def tracking_error_rms(self, skip_s: float = 0.0) -> float:
        """Root-mean-square distance between ball and target after the first ``skip_s`` seconds."""
        keep = self.time_s >= skip_s
        return float(np.sqrt(np.mean((self.height_mm[keep] - self.target_mm[keep]) ** 2)))


def simulate_closed_loop(
    config: M4Config,
    generator_model: ModelParameters,
    plant_model: ModelParameters,
    duration_s: float,
    *,
    changes: Sequence[Change] = (),
    use_feed_forward: bool = True,
    gains: ControllerGains | None = None,
    frame_rate_hz: float = 60.0,
    noise_mm: float = 0.0,
    seed: int = 0,
    start_on_grille: bool = False,
    fault_at_s: float | None = None,
    record_session: bool = False,
    ghost_model: ModelParameters | None = None,
    record_commands: bool = False,
    play_game: bool = False,
) -> SimulationResult:
    """Simulates the rig following the trajectory generator for ``duration_s`` seconds.

    ``generator_model`` is the model the trajectory generator believes in (feed-forward and
    feasibility); ``plant_model`` is the simulated truth, so the two can differ on purpose.
    With ``start_on_grille`` the run begins idle with the ball on the bottom grille, is
    started after one second and launched; otherwise the ball starts floating at the target.
    With ``record_session`` and ``record_commands`` every change also goes into the session
    as the gateway's ``command`` and the trajectory program's ``ack``.

    With ``play_game`` game mode is the zone game of contract 1.1.0: a simulated player
    flies the ball with the potentiometer (``zone_game.py``) and the status carries the game
    phase, score, zone and whether the ball is in it. Without it the ball holds M4's centre
    in game mode, as the trajectory program asks.
    """
    gains = gains or ControllerGains()
    rng = np.random.default_rng(seed)
    generator = TrajectoryGenerator(config, generator_model, start_time=0.0)
    floor, ceiling = config.rig.ball_floor_mm, config.rig.ball_ceiling_mm
    frame_s = 1.0 / frame_rate_hz
    frames = int(round(duration_s * frame_rate_hz))

    start_height = floor if start_on_grille else generator.sample(0.0).height
    plant = PlantSimulator(
        plant_model,
        start_height,
        floor,
        ceiling,
        bottom_rpm=0.0 if start_on_grille else plant_model.hover_rpm,
    )
    state = wire.STATE_IDLE if start_on_grille else wire.STATE_RUN
    start_at_s = 1.0
    launch_rpm = generator_model.hover_rpm * 1.15

    ghost = None
    if record_session and ghost_model is not None:
        ghost = GhostPredictor(ghost_model, config.ghost, config.rig)

    game = ZoneGame(LOWEST_STRIP_MM, HIGHEST_STRIP_MM, rng)
    player = SimulatedPlayer(1000.0 * plant_model.hover_rpm / plant_model.bottom_max_rpm, rng)
    gaming = False

    pending = sorted(changes, key=lambda change: change.time_s)
    next_change = 0
    integral = 0.0
    previous_height: float | None = None

    result = SimulationResult(
        time_s=np.zeros(frames),
        target_mm=np.zeros(frames),
        height_mm=np.zeros(frames),
        bottom_rpm=np.zeros(frames),
        wanted_rpm=np.zeros(frames),
        feed_forward_rpm=np.zeros(frames),
        assist_level=np.zeros(frames, dtype=int),
        game_active=np.zeros(frames, dtype=bool),
    )
    board_session, vision_session, model_session = 0x3C0FFEE1, 0x2B1D0C02, 0x4D0DE104
    gateway_session, trajectory_session = 0x5A7E1A05, 0x4D0DE103
    board_clock_offset_ms = 5000

    for frame in range(frames):
        t = frame * frame_s
        while next_change < len(pending) and pending[next_change].time_s <= t:
            change = pending[next_change]
            decision = generator.request(t, change.parameter, change.value)
            result.decisions.append((change, decision))
            if not decision.accepted:
                result.refused.append((change, decision.reason))
            if record_session and record_commands:
                t_ms = int(round(t * 1000.0))
                request_id = len(result.decisions)
                result.session_lines.append(
                    (
                        t_ms,
                        wire.command_dict(
                            gateway_session, t_ms, change.parameter, change.value, request_id
                        ),
                    )
                )
                result.session_lines.append(
                    (
                        t_ms + 1,
                        wire.ack_dict(
                            trajectory_session,
                            t_ms,
                            request_id,
                            decision.accepted,
                            decision.applied,
                            decision.reason,
                        ),
                    )
                )
            next_change += 1

        measured = plant.ball.height_mm + (rng.normal(0.0, noise_mm) if noise_mm > 0.0 else 0.0)
        target = generator.sample(t).height
        point = generator.point(t)
        feed_forward = float(point.feed_forward_rpm) if use_feed_forward else 0.0
        assist = point.assist_level if use_feed_forward else 0

        if fault_at_s is not None and t >= fault_at_s:
            state = wire.STATE_FAULT
        elif state == wire.STATE_IDLE and start_on_grille and t >= start_at_s:
            state = wire.STATE_LAUNCH
        elif state == wire.STATE_LAUNCH and measured > 30.0:
            state = wire.STATE_RUN
            integral = 0.0
            previous_height = None

        in_game = (
            play_game and state == wire.STATE_RUN and generator.settings.mode == wire.MODE_GAME
        )
        if in_game and not gaming:
            game.start(t)
            player.reset()
        elif gaming and not in_game:
            game.stop()
            integral = 0.0
            previous_height = None
        gaming = in_game
        if gaming:
            game.step(t, frame_s, measured)

        if gaming:
            # M3 in game mode: the blower follows the player's knob; 0 outside playing.
            knob = (
                player.turn(t, frame_s, measured, game.zone_centre_mm(game.zone))
                if game.phase == wire.GAME_PLAYING
                else 0.0
            )
            wanted = knob * plant_model.bottom_max_rpm / 1000.0
            if knob > 0.0:
                wanted = max(wanted, plant_model.bottom_min_rpm)
            top_power, assist = 0.0, 0
        elif state == wire.STATE_RUN:
            error = target - measured
            integral += gains.ki * error * frame_s
            integral = min(max(integral, -gains.integral_limit_rpm), gains.integral_limit_rpm)
            derivative = (
                0.0
                if previous_height is None
                else -gains.kd * (measured - previous_height) / frame_s
            )
            wanted = (
                generator_model.hover_rpm + gains.kp * error + integral + derivative + feed_forward
            )
            wanted = min(max(wanted, plant_model.bottom_min_rpm), plant_model.bottom_max_rpm)
            top_power = float(plant_model.assist_duty_permille[assist])
            previous_height = measured
        elif state == wire.STATE_LAUNCH:
            wanted, top_power, assist = launch_rpm, 0.0, 0
        else:
            wanted, top_power, assist = 0.0, 0.0, 0

        result.time_s[frame] = t
        result.target_mm[frame] = target
        result.height_mm[frame] = plant.ball.height_mm
        result.bottom_rpm[frame] = plant.bottom_rpm
        result.wanted_rpm[frame] = wanted
        result.feed_forward_rpm[frame] = feed_forward
        result.assist_level[frame] = assist
        result.game_active[frame] = gaming

        if record_session:
            t_ms = int(round(t * 1000.0))
            velocity = plant.ball.velocity_mm_s
            result.session_lines.append(
                (
                    t_ms + 2,
                    wire.height_dict(
                        vision_session,
                        t_ms,
                        raw_mm=measured,
                        filtered_mm=measured,
                        velocity_mm_s=velocity,
                        valid=True,
                        frame=frame,
                        capture_us=t_ms * 1000,
                        fps=frame_rate_hz,
                    ),
                )
            )
            if frame % 2 == 0:
                status_message = wire.status_dict(
                    board_session,
                    t_ms + board_clock_offset_ms,
                    state=state,
                    mode=generator.settings.mode,
                    target_mm=None if gaming else target,
                    height_mm=measured,
                    bottom_rpm=plant.bottom_rpm,
                    bottom_power=1000.0 * plant.bottom_rpm / plant_model.bottom_max_rpm,
                    top_power=top_power,
                    fault=1 if state == wire.STATE_FAULT else 0,
                    game_phase=game.phase if gaming else None,
                    game_score=game.score if gaming else None,
                    game_zone=game.zone if gaming else None,
                    game_in_zone=game.in_zone if gaming else None,
                )
                result.session_lines.append((t_ms + 3, status_message))
                if ghost is not None:
                    predicted = ghost.update(wire.status_from(status_message))
                    if predicted is not None:
                        result.session_lines.append(
                            (t_ms + 4, wire.model_height_dict(model_session, t_ms, predicted))
                        )

        plant.step(wanted, top_power, frame_s)

    return result

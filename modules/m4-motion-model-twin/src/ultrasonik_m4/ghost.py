"""Ghost-ball predictor: the height the plant model predicts from the measured blower speeds.

For every ``status`` message the predictor moves the ball model forward from the previous
message to this one, using the measured bottom-blower speed and the top blower's applied
power from both messages. The time step is the difference of the two message times, both
taken from the control board's own clock, so times of different devices are never compared.

The prediction is restarted from the measured height

- at every Start (the state enters launch or run),
- when the gap between predicted and measured height exceeds ``reset_gap_mm`` (10 cm),
- after a silence longer than ``restart_after_s`` or a restart of the control board.

Between restarts the model runs on its own, so the gap to the real ball shows how well
the model predicts the next seconds. There is no ghost ball while the rig is idle or in fault.

The same class serves the live model program and the offline computation, so both give
the same numbers for the same messages.
"""

from __future__ import annotations

from collections.abc import Iterable

from . import wire
from .config import GhostConfig, RigConfig
from .model import BallState, ModelParameters, advance_ball

_FLYING = (wire.STATE_LAUNCH, wire.STATE_RUN)


class GhostPredictor:
    """Predicts the ball height from ``status`` messages."""

    def __init__(self, model: ModelParameters, ghost: GhostConfig, rig: RigConfig) -> None:
        self._model = model
        self._ghost = ghost
        self._rig = rig
        self._session: int | None = None
        self._last: wire.Status | None = None
        self._ball: BallState | None = None
        self.restarts = 0

    def update(self, status: wire.Status) -> float | None:
        """Takes one ``status`` and returns the predicted height in mm, or ``None``.

        ``None`` means there is no ghost ball for this message: the rig is not flying, no
        measured height is available to start from, or the message is older than the last.
        """
        if status.header.session != self._session:
            self._session = status.header.session
            self._last = None
            self._ball = None

        if status.state not in _FLYING:
            self._last = status
            self._ball = None
            return None

        last = self._last
        if last is not None and status.header.t_ms <= last.header.t_ms:
            return None

        step_s = None if last is None else (status.header.t_ms - last.header.t_ms) / 1000.0
        just_started = last is None or last.state not in _FLYING
        too_long = step_s is not None and step_s > self._ghost.restart_after_s

        if self._ball is None or just_started or too_long or step_s is None:
            self._restart(status)
        else:
            assert last is not None
            self._ball = advance_ball(
                self._model,
                self._ball,
                last.bottom_rpm,
                status.bottom_rpm,
                last.top_power,
                status.top_power,
                step_s,
                self._rig.ball_floor_mm,
                self._rig.ball_ceiling_mm,
                self._ghost.max_step_s,
            )
            measured = status.height_mm
            if (
                measured is not None
                and abs(self._ball.height_mm - measured) > self._ghost.reset_gap_mm
            ):
                self._ball = BallState(measured, 0.0, self._ball.top_effect)
                self.restarts += 1

        self._last = status
        return None if self._ball is None else self._ball.height_mm

    def _restart(self, status: wire.Status) -> None:
        if status.height_mm is None:
            self._ball = None
            return
        self._ball = BallState(status.height_mm, 0.0, status.top_power)
        self.restarts += 1


def predict_offline(
    model: ModelParameters, ghost: GhostConfig, rig: RigConfig, statuses: Iterable[wire.Status]
) -> list[float | None]:
    """Predicted height for each ``status`` of a recorded session, in order."""
    predictor = GhostPredictor(model, ghost, rig)
    return [predictor.update(status) for status in statuses]

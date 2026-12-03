"""Loads the Module 4 configuration file (``config/m4.toml``).

All addresses, ports, rates and limits come from this file, so no program contains
a port number or a file path of its own.
"""

from __future__ import annotations

import tomllib
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Any

# The module folder: this file is <module folder>/src/ultrasonik_m4/config.py.
M4_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_CONFIG_PATH = M4_ROOT / "config" / "m4.toml"


class ConfigError(ValueError):
    """The configuration file is missing a value or holds an invalid one."""


@dataclass(frozen=True)
class NetworkConfig:
    trajectory_bind_host: str
    trajectory_port: int
    model_bind_host: str
    model_port: int
    control_board_host: str
    control_board_port: int
    gateway_host: str
    gateway_port: int


@dataclass(frozen=True)
class TrajectoryConfig:
    send_rate_hz: float
    horizon_ms: int
    point_interval_ms: int
    centre_step_min_s: float
    frequency_ramp_min_s: float
    wave_stop_min_s: float


@dataclass(frozen=True)
class DefaultSettings:
    mode: str
    centre_mm: float
    upper_amplitude_mm: float
    lower_amplitude_mm: float
    frequency_hz: float
    rise_fall_ratio: float
    top_assist: int


@dataclass(frozen=True)
class LimitsConfig:
    usable_min_mm: float
    usable_max_mm: float
    frequency_min_hz: float
    frequency_max_hz: float
    rise_fall_ratio_min: float
    rise_fall_ratio_max: float


@dataclass(frozen=True)
class FeasibilityConfig:
    steady_share: float
    centre_step_share: float
    frequency_ramp_share: float


@dataclass(frozen=True)
class GhostConfig:
    reset_gap_mm: float
    max_step_s: float
    restart_after_s: float


@dataclass(frozen=True)
class RigConfig:
    ball_floor_mm: float
    ball_ceiling_mm: float


@dataclass(frozen=True)
class M4Config:
    network: NetworkConfig
    trajectory: TrajectoryConfig
    defaults: DefaultSettings
    limits: LimitsConfig
    feasibility: FeasibilityConfig
    ghost: GhostConfig
    rig: RigConfig
    model_parameter_file: Path
    source: Path
    # How late the measured heights are (camera and filter of M2); the fit undoes it.
    camera_delay_s: float = 0.0

    def with_network(self, **changes: Any) -> M4Config:
        """Returns a copy with some network values replaced (used by the tests)."""
        return replace(self, network=replace(self.network, **changes))

    def with_model_file(self, path: Path) -> M4Config:
        """Returns a copy that reads the model parameter file from another path."""
        return replace(self, model_parameter_file=Path(path))


def _section(data: dict[str, Any], name: str) -> dict[str, Any]:
    section = data.get(name)
    if not isinstance(section, dict):
        raise ConfigError(f"section [{name}] is missing")
    return section


def _build(cls: type, section: dict[str, Any], name: str) -> Any:
    fields = cls.__dataclass_fields__  # type: ignore[attr-defined]
    missing = [key for key in fields if key not in section]
    if missing:
        raise ConfigError(f"section [{name}] is missing: {', '.join(missing)}")
    unknown = [key for key in section if key not in fields]
    if unknown:
        raise ConfigError(f"section [{name}] has unknown keys: {', '.join(unknown)}")
    return cls(**{key: section[key] for key in fields})


def _validate(config: M4Config) -> None:
    net = config.network
    for label, port in (
        ("trajectory_port", net.trajectory_port),
        ("model_port", net.model_port),
        ("control_board_port", net.control_board_port),
        ("gateway_port", net.gateway_port),
    ):
        if not isinstance(port, int) or not 0 <= port <= 65535:
            raise ConfigError(f"[network] {label} must be a port number, got {port!r}")
    traj = config.trajectory
    if traj.send_rate_hz <= 0:
        raise ConfigError("[trajectory] send_rate_hz must be positive")
    if traj.horizon_ms <= 0 or traj.point_interval_ms <= 0:
        raise ConfigError("[trajectory] horizon_ms and point_interval_ms must be positive")
    if traj.horizon_ms % traj.point_interval_ms != 0:
        raise ConfigError("[trajectory] horizon_ms must be a multiple of point_interval_ms")
    lim = config.limits
    if not lim.usable_min_mm < lim.usable_max_mm:
        raise ConfigError("[limits] usable_min_mm must be below usable_max_mm")
    if not 0 < lim.frequency_min_hz < lim.frequency_max_hz:
        raise ConfigError("[limits] frequency range is invalid")
    if not 0 < lim.rise_fall_ratio_min <= lim.rise_fall_ratio_max:
        raise ConfigError("[limits] rise_fall_ratio range is invalid")
    feas = config.feasibility
    shares = (feas.steady_share, feas.centre_step_share, feas.frequency_ramp_share)
    if any(share <= 0 for share in shares) or sum(shares) > 1.0:
        raise ConfigError("[feasibility] shares must be positive and add up to at most 1")
    if not config.rig.ball_floor_mm < config.rig.ball_ceiling_mm:
        raise ConfigError("[rig] ball_floor_mm must be below ball_ceiling_mm")


def load_config(path: Path | str | None = None) -> M4Config:
    """Reads and checks the configuration file. ``None`` reads ``config/m4.toml``."""
    config_path = Path(path) if path is not None else DEFAULT_CONFIG_PATH
    try:
        with config_path.open("rb") as handle:
            data = tomllib.load(handle)
    except FileNotFoundError as error:
        raise ConfigError(f"configuration file not found: {config_path}") from error
    except tomllib.TOMLDecodeError as error:
        raise ConfigError(f"configuration file {config_path} is not valid TOML: {error}") from error

    model_section = _section(data, "model")
    if "parameter_file" not in model_section:
        raise ConfigError("section [model] is missing: parameter_file")
    model_path = Path(model_section["parameter_file"])
    if not model_path.is_absolute():
        model_path = M4_ROOT / model_path
    delay_ms = model_section.get("camera_delay_ms", 0.0)
    if isinstance(delay_ms, bool) or not isinstance(delay_ms, (int, float)):
        raise ConfigError(f"[model] camera_delay_ms must be a number, got {delay_ms!r}")
    if not 0.0 <= delay_ms <= 500.0:
        raise ConfigError("[model] camera_delay_ms must be between 0 and 500")

    config = M4Config(
        network=_build(NetworkConfig, _section(data, "network"), "network"),
        trajectory=_build(TrajectoryConfig, _section(data, "trajectory"), "trajectory"),
        defaults=_build(DefaultSettings, _section(data, "defaults"), "defaults"),
        limits=_build(LimitsConfig, _section(data, "limits"), "limits"),
        feasibility=_build(FeasibilityConfig, _section(data, "feasibility"), "feasibility"),
        ghost=_build(GhostConfig, _section(data, "ghost"), "ghost"),
        rig=_build(RigConfig, _section(data, "rig"), "rig"),
        model_parameter_file=model_path,
        source=config_path,
        camera_delay_s=float(delay_ms) / 1000.0,
    )
    _validate(config)
    return config

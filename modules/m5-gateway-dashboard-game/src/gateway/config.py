"""Gateway configuration: ports from the contract, addresses and paths from a JSON file.

Example: config/gateway.example.json. Copy it to config/gateway.json for your
machine (that copy is not committed). Every key is optional.
"""
from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path

from . import contract_path  # noqa: F401
from ultrasonik_contract import spec

MODULE_DIR = Path(__file__).resolve().parents[2]


@dataclass
class GatewayConfig:
    bind_host: str = "0.0.0.0"
    gateway_port: int = 5010
    http_host: str = "0.0.0.0"
    http_port: int = 8080
    # where commands go: module -> (host, port)
    destinations: dict[str, tuple[str, int]] = field(default_factory=dict)
    log_dir: Path = MODULE_DIR / "logs"
    web_dir: Path = MODULE_DIR / "src" / "dashboard" / "dist"
    forward_hz: float = 30.0
    ack_timeout_ms: int = 500
    offline_ms: int = 3000
    health_period_ms: int = 1000
    log_enabled: bool = True

    @classmethod
    def load(cls, path: Path | None = None) -> "GatewayConfig":
        ports = spec.ports()
        t = spec.timeouts_ms()
        cfg = cls(gateway_port=ports["m5_gateway"], http_port=ports["http_websocket"],
                  ack_timeout_ms=t["command_unconfirmed"], offline_ms=t["module_offline"])
        # "auto": the address the module's own messages come from (the control board gets its
        # address from the hotspot's DHCP, so nobody has to type it in); a fixed host overrides it
        cfg.destinations = {
            "m2": ("auto", ports["m2_command"]),
            "m3": ("auto", ports["m3_control"]),
            "m4": ("auto", ports["m4_trajectory"]),
        }
        if path is None:
            return cfg
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        for key in ("bind_host", "gateway_port", "http_host", "http_port", "forward_hz", "log_enabled"):
            if key in data:
                setattr(cfg, key, data[key])
        for mod, dest in data.get("destinations", {}).items():
            cfg.destinations[mod] = (dest["host"], int(dest["port"]))
        base = Path(path).resolve().parent
        if "log_dir" in data:
            cfg.log_dir = (base / data["log_dir"]).resolve()
        if "web_dir" in data:
            cfg.web_dir = (base / data["web_dir"]).resolve()
        return cfg

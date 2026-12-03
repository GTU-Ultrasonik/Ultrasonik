"""Settings: one JSON file plus a per-system camera profile (Section 2.7).

Every module path is resolved with pathlib from the module folder, so the same
command works on Windows and Linux. A local `config/m2_config.json` (not
committed) overrides the example file key by key.
"""
from __future__ import annotations

import copy
import json
import platform
from pathlib import Path
from typing import Any

MODULE_ROOT = Path(__file__).resolve().parents[2]
CONFIG_DIR = MODULE_ROOT / "config"
EXAMPLE_CONFIG = CONFIG_DIR / "m2_config.example.json"
LOCAL_CONFIG = CONFIG_DIR / "m2_config.json"
PROFILE_DIR = CONFIG_DIR / "camera_profiles"


def _merge(base: dict, over: dict) -> dict:
    out = copy.deepcopy(base)
    for k, v in over.items():
        if isinstance(v, dict) and isinstance(out.get(k), dict):
            out[k] = _merge(out[k], v)
        else:
            out[k] = copy.deepcopy(v)
    return out


def _strip_comments(d: Any) -> Any:
    if isinstance(d, dict):
        return {k: _strip_comments(v) for k, v in d.items() if not k.startswith("_")}
    return d


def load_config(path: str | Path | None = None, overrides: dict | None = None) -> dict:
    """Example config, then the local or given file on top, then `overrides`."""
    cfg = json.loads(EXAMPLE_CONFIG.read_text(encoding="utf-8"))
    extra = Path(path) if path else (LOCAL_CONFIG if LOCAL_CONFIG.exists() else None)
    if extra is not None:
        cfg = _merge(cfg, json.loads(Path(extra).read_text(encoding="utf-8")))
    if overrides:
        cfg = _merge(cfg, overrides)
    return _strip_comments(cfg)


def system_name() -> str:
    return platform.system().lower()  # "windows", "linux", "darwin"


def load_camera_profile(name: str = "auto") -> dict:
    """Per-system camera profile: backend order, exposure, gain, focus (units differ per system)."""
    if name == "auto":
        name = system_name()
    path = Path(name) if name.endswith(".json") else PROFILE_DIR / f"{name}.json"
    return _strip_comments(json.loads(path.read_text(encoding="utf-8")))


def resolve(path: str | Path) -> Path:
    """Relative paths in the config are relative to the module folder."""
    p = Path(path)
    return p if p.is_absolute() else MODULE_ROOT / p

"""Reads and writes the model parameter file.

The fitting program writes this JSON file after characterization. The trajectory program,
the model program and the simulator of the control firmware read it. Until it exists the
programs use the built-in values in ``model.py``.
"""

from __future__ import annotations

import json
import logging
from pathlib import Path
from typing import Any

from .model import BUILTIN_PARAMETERS, ModelError, ModelParameters

FORMAT_NAME = "ultrasonik-model-parameters"
FORMAT_VERSION = 1

COEFFICIENT_KEYS = (
    "hover_rpm",
    "terminal_velocity_mm_s",
    "tau_bottom_s",
    "top_gain_rpm",
    "tau_top_s",
)
LIMIT_KEYS = ("bottom_min_rpm", "bottom_max_rpm")


class ModelFileError(ValueError):
    """The model parameter file exists but cannot be used."""


def to_document(params: ModelParameters, source: str, fit: dict[str, Any] | None = None) -> dict:
    """Builds the JSON document for a set of parameters."""
    return {
        "format": FORMAT_NAME,
        "version": FORMAT_VERSION,
        "source": source,
        "units": {
            "hover_rpm": "rpm",
            "terminal_velocity_mm_s": "mm/s",
            "tau_bottom_s": "s",
            "top_gain_rpm": "rpm at full top-blower power",
            "tau_top_s": "s",
            "bottom_min_rpm": "rpm",
            "bottom_max_rpm": "rpm",
            "assist_duty_permille": "per mille, assist levels 0 to 3",
        },
        "coefficients": {key: float(getattr(params, key)) for key in COEFFICIENT_KEYS},
        "limits": {key: float(getattr(params, key)) for key in LIMIT_KEYS},
        "assist_duty_permille": list(params.assist_duty_permille),
        "fit": fit or {},
    }


def save_model_file(
    path: Path | str, params: ModelParameters, source: str, fit: dict[str, Any] | None = None
) -> Path:
    """Writes the parameters to ``path`` and returns the path."""
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    document = to_document(params, source, fit)
    with target.open("w", encoding="utf-8", newline="\n") as handle:
        json.dump(document, handle, indent=2)
        handle.write("\n")
    return target


def load_model_file(path: Path | str) -> ModelParameters:
    """Reads a model parameter file. Raises FileNotFoundError or ModelFileError."""
    source = Path(path)
    with source.open("r", encoding="utf-8") as handle:
        try:
            document = json.load(handle)
        except json.JSONDecodeError as error:
            raise ModelFileError(f"{source} is not valid JSON: {error}") from error
    if not isinstance(document, dict) or document.get("format") != FORMAT_NAME:
        raise ModelFileError(f"{source} is not a model parameter file")
    if document.get("version") != FORMAT_VERSION:
        raise ModelFileError(
            f"{source} has version {document.get('version')!r}, expected {FORMAT_VERSION}"
        )
    coefficients = document.get("coefficients")
    limits = document.get("limits")
    if not isinstance(coefficients, dict) or not isinstance(limits, dict):
        raise ModelFileError(f"{source} has no coefficients or limits")
    try:
        values = {key: float(coefficients[key]) for key in COEFFICIENT_KEYS}
        values.update({key: float(limits[key]) for key in LIMIT_KEYS})
        duties = tuple(int(duty) for duty in document["assist_duty_permille"])
        return ModelParameters(assist_duty_permille=duties, **values)
    except (KeyError, TypeError, ValueError) as error:
        if isinstance(error, ModelError):
            raise ModelFileError(f"{source}: {error}") from error
        raise ModelFileError(f"{source} is missing or has a wrong value: {error}") from error


def load_model_or_builtin(
    path: Path | str, logger: logging.Logger | None = None
) -> tuple[ModelParameters, bool]:
    """Returns the parameters from ``path`` and ``True``, or the built-in values and ``False``.

    A missing or unusable file is reported through the logger and never stops the program.
    """
    log = logger or logging.getLogger(__name__)
    try:
        return load_model_file(path), True
    except FileNotFoundError:
        log.warning("model parameter file not found: %s; using built-in values", path)
    except ModelFileError as error:
        log.warning("model parameter file not usable (%s); using built-in values", error)
    return BUILTIN_PARAMETERS, False

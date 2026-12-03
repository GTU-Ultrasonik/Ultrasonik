"""Ultrasonik shared message contract (Python implementation).

    from ultrasonik_contract import binary, jsonmsg, files, spec

binary  : serial frames, CRC, streaming decoder, sequence tracking
jsonmsg : JSON/UDP messages: make, encode, decode, validate
files   : session log, characterization dataset and model file validators
spec    : the contract file (ports, timeouts, enums, parameter table)

Command-line validator:  python -m ultrasonik_contract <file> [...]
"""
from . import binary, files, jsonmsg, spec
from .spec import ContractError

__version__ = spec.version()
__all__ = ["binary", "files", "jsonmsg", "spec", "ContractError", "__version__"]

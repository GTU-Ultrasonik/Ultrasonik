"""Asks the operating system to run a program at a higher priority, when it allows it.

The trajectory and model programs send a message every 33 ms. They sleep most of the time,
but the operating system may wake a normal program late when the computer is busy. A higher
priority makes that less likely. Nothing depends on it: when the system refuses, the program
runs at normal priority and says so in its log.

- Windows: the process gets the "high" priority class, which needs no administrator rights.
- Linux and other systems: the nice value is lowered, which only an administrator may do.
"""

from __future__ import annotations

import logging
import os
import sys

# Priority class of SetPriorityClass on Windows.
_HIGH_PRIORITY_CLASS = 0x00000080
# Nice value asked for on Linux (0 is normal, -20 the highest priority).
_NICE_TARGET = -10


def raise_priority(log: logging.Logger) -> bool:
    """Raises the priority of the running process. Returns True when it was raised."""
    if sys.platform == "win32":
        try:
            import ctypes
            from ctypes import wintypes

            kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
            # Declared types: a HANDLE is 64 bits wide on 64-bit Windows.
            kernel32.GetCurrentProcess.restype = wintypes.HANDLE
            kernel32.GetCurrentProcess.argtypes = []
            kernel32.SetPriorityClass.restype = wintypes.BOOL
            kernel32.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
            process = kernel32.GetCurrentProcess()
            if kernel32.SetPriorityClass(process, _HIGH_PRIORITY_CLASS):
                log.info("running at high priority")
                return True
            error = ctypes.get_last_error()
            log.info("running at normal priority (the system refused: error %d)", error)
        except (AttributeError, OSError) as problem:
            log.info("running at normal priority (%s)", problem)
        return False
    try:
        current = os.nice(0)
        if current > _NICE_TARGET:
            os.nice(_NICE_TARGET - current)
        log.info("running at high priority (nice %d)", os.nice(0))
        return True
    except (AttributeError, OSError):
        log.info("running at normal priority (a higher one needs administrator rights)")
        return False

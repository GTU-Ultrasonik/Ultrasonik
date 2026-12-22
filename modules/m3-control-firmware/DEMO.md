# M3 stand-alone demonstration — December 4

**Scope:** This is the software-only virtual-board rehearsal/fallback. Section 6.6 of the project documentation specifies the actual control board with a simulated ball, live graphs, a step and wave, fault tests, reset sequence and reports from both operating systems. Complete that hardware-in-the-loop demonstration when the board is available; do not present this fallback as its replacement without instructor approval.

## Windows preparation (virtual board, no ESP32)

From a clean checkout of the approved branch, enter modules/m3-control-firmware. Needed: CMake 3.25+ and
Visual Studio (or gcc). Prepare before class, the first build downloads Unity and raylib:

```powershell
cmake --workflow --preset default
```

It builds everything and runs the unit tests, every scenario, 110 failure runs and the performance suite.
The reports are in `build/reports/`. The ESP32 firmware is built separately with `pio run -e esp32`.

## Live demonstration

Run `build/Release/m3_panel` and choose **Virtual board**. The virtual board compiles the shared M3 control core. Partner inputs come from stand-ins.

1. Observe power-up Fault; Reset and Start. Show state, height, target and blower RPM.
2. Move target from 500 to 600 mm; show closed-loop tracking.
3. Parameter: set kp to 2.2 and show the board's answer. Set kp 999; show the refusal. Click the name until `abs_max_rpm` and set 6000: refused, read-only. Restore Kp to 1.8.
4. Inject camera off, show disabled command and Fault. Restore camera; verify no auto-start. Reset, then Start.
5. Repeat with only predicted or M1 fault. Close the window; the run's files are in `reports/generated/`.
6. Run `build/Release/m3_verify safety` and `build/Release/m3_verify performance` (seconds each). Show the measured limits in the reports.
7. Run `build/Release/m3_panel --scenario step` (30 s) and show overshoot and settling time, then `--scenario targets` with network delay up to 150 ms and show the target playback error (not ball tracking error). Let the instructor change an input, for example `--amp`, `--freq`, `--max-delay` or `--fault-at`.
8. Open a run's SVG plot and JSON. Copy the report folder with the evidence.

## Acceptance vs limitations

- R3.1–R3.11 and R3.13: consult software evidence and individual checks; R3.3 specifically requires actual ESP32 timing, and physical R3.4 and safety timing remain separate.
- R3.12: actual rig only. No virtual test proves physical levitation, power cutoff or actual Wi-Fi latency.
- Repeat latest ESP32 HIL with no actual blowers attached once the board is available, including strict 100 ms fan_state limit and 600 s latency test.
- Game UART and fan_config policy / physical verification and frozen shared contract remain team integration work.
- Do not present historical or dirty-tree evidence as verification of the current commit. Save fresh reports or CI artifacts after committing. Local generated reports are not tracked by Git.
- R3.11 stuck warning is verified from the instant all warning conditions hold, not from the instant the ball first sticks; confirm the timing origin against the documented test.
- R3.13 remains partial until clean-checkout Windows and Linux results exist for the final revision.
- GUI visual rehearsal on the presenting Windows laptop is required; CI does not open the panel.

# M3 stand-alone demonstration — December 4

**Scope:** This is the software-only virtual-board rehearsal/fallback. Section 6.6 of the project documentation specifies the actual control board with a simulated ball, live graphs, a step and wave, fault tests, reset sequence and reports from both operating systems. Complete that hardware-in-the-loop demonstration when the board is available; do not present this fallback as its replacement without instructor approval.

## Windows preparation (virtual board, no ESP32)

From a clean checkout of the approved branch, enter modules/m3-control-firmware.
Use Python 3.11+ with Tk, GCC on PATH (MinGW-w64 recommended on Windows), and install pinned dependencies. Launch a normal Windows PowerShell, not a sandboxed Codex terminal. Activate the existing `.venv` first (create one with `python -m venv .venv` if absent):

```powershell
.\.venv\Scripts\Activate.ps1
```

```powershell
python --version
gcc --version
python -m tkinter
python -m pip install -r requirements.txt
python -m unittest discover -s verification_ui -p 'test_*.py'
python tests/run_all.py
# After the software runner builds the Windows virtual board:
python verification_ui/verification.py safety .pio/vboard/vboard.exe
python verification_ui/verification.py performance .pio/vboard/vboard.exe
python verification_ui/app.py
```

Close the Tk test window before proceeding. Check `$LASTEXITCODE` after each test command and stop on failure. Run the full batches before class; during a short demo, open the saved reports instead of waiting for all 120 runs. First firmware builds may download tools; prepare before class. If the firmware toolchain is unavailable, the fallback is `python tests/run_all.py --no-firmware` (not a firmware build claim).

## Live demonstration

In **M3 Test Paneli**, choose **Sanal kart** and **Canlı paneli aç**. The virtual board compiles the shared M3 control core. Partner inputs come from stand-ins. Use `python verification_ui/app.py --advanced` for the Verification Center steps below.

1. Observe power-up Fault; Reset and Start. Show state, height, target and blower RPM.
2. Move target from 500 to 600 mm; show closed-loop tracking.
3. Open Live PID / parameters. Change Kp to 2.2 and inspect actual ACK/applied value. Enter Kp 999; show refusal. Test read-only rejection. Restore Kp to 1.8.
4. Inject camera off, show disabled command and Fault. Restore camera; verify no auto-start. Reset, then Start.
5. Repeat with bridged only or M1 fault. Close the live panel.
6. In **Test Laboratory → Fixed verification suites**, run **Safety** and **Performance**. Inspect measured limits and reports.
7. In **Explore scenarios**, run the 300 → 500 mm step and show overshoot and settling time. Run a wave with network delay up to 150 ms and show target playback error (not ball tracking error). Let the instructor change active inputs; for a wave change amplitude, frequency or delay, or for a fault change injection time. Custom runs are exploratory, not official acceptance verdicts.
8. The new result opens in **Evidence and Graphs**. Inspect the actual inputs, criteria, CSV graphs and report. Copy the generated folder with the evidence and working-tree status.

## Acceptance vs limitations

- R3.1–R3.11 and R3.13: consult software evidence and individual checks; R3.3 specifically requires actual ESP32 timing, and physical R3.4 and safety timing remain separate.
- R3.12: actual rig only. No virtual test proves physical levitation, power cutoff or actual Wi-Fi latency.
- Repeat latest ESP32 HIL with no actual blowers attached once the board is available, including strict 100 ms fan_state limit and 600 s latency test.
- Game UART and fan_config policy / physical verification and frozen shared contract remain team integration work.
- Do not present historical or dirty-tree evidence as verification of the current commit. Save fresh reports or CI artifacts after committing. Local generated reports are not tracked by Git.
- R3.11 stuck warning is verified from the instant all warning conditions hold, not from the instant the ball first sticks; confirm the timing origin against the documented test.
- R3.13 remains partial until clean-checkout Windows and Linux results exist for the final revision.
- GUI visual rehearsal on the presenting Windows laptop is required; CI helper tests do not open the GUI.

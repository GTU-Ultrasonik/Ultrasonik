# M3 stand-alone demonstration — December 4

## Windows preparation (virtual board, no ESP32)

From a clean checkout of the approved branch, enter modules/m3-control-firmware.
Use Python 3.11+ with Tk, GCC on PATH (MinGW-w64 on Windows), and install pinned dependencies.

```powershell
python --version
gcc --version
python -m tkinter
python -m pip install -r requirements.txt
python verification_ui/test_verification_ui.py
python verification_ui/test_demo_readiness.py
python tests/run_all.py
python verification_ui/app.py
```

Close the Tk test window before proceeding. First firmware builds may download tools; prepare before class. If the firmware toolchain is unavailable, the fallback is `python tests/run_all.py --no-firmware` (not a firmware build claim).

## Live demonstration

Select Virtual board, then Manual demo + live PID parameters. The virtual board compiles the real hardware-free M3 control core; all partner inputs are stand-ins. This is not the M5 dashboard.

1. Observe power-up Fault; Reset and Start. Show state, height, target and blower RPM.
2. Move target from 500 to 600 mm; show closed-loop tracking.
3. Open Live PID / parameters. Change Kp to 2.2 and inspect actual ACK/applied value. Enter Kp 999; show refusal. Test read-only rejection. Restore Kp to 1.8.
4. Inject camera off, show disabled command and Fault. Restore camera; verify no auto-start. Reset, then Start.
5. Repeat with bridged only or M1 fault. Close the live panel.
6. Run Virtual safety batch and Virtual performance batch; inspect measured limits and reports.
7. Open Custom virtual test / editable inputs. Ask the instructor to choose noise, drop fraction, target, model scale or seed. Show input and output evidence and plot. For wave choose targets and set amplitude/frequency/delay; for a fault choose its injection time.
8. Open Evidence & graphs, inspect generated JSON/Markdown, CSV and plots. Copy the generated folder with exact commit, inputs and seed. Custom tests are not official acceptance verdicts.

## Acceptance vs limitations

- R3.1–R3.11 and R3.13: consult software evidence and individual checks; R3.3 specifically requires actual ESP32 timing, and physical R3.4 and safety timing remain separate.
- R3.12: actual rig only. No virtual test proves physical levitation, power cutoff or actual Wi-Fi latency.
- Repeat latest ESP32 HIL with no actual blowers attached once the board is available, including strict 100 ms fan_state limit and 600 s latency test.
- Game UART and fan_config policy / physical verification and frozen shared contract remain team integration work.
- Do not present historical or dirty-tree evidence as verification of the current commit. Save fresh reports.
- GUI visual rehearsal on the presenting Windows laptop is required; CI helper tests do not open the GUI.

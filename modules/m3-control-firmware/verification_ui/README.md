# M3 Verification Center

From the module directory on Windows, use the existing virtual environment. Virtual runs compile the shared C control core and require GCC on PATH. The interface uses Tk and Matplotlib.

```powershell
.\.venv\Scripts\python.exe .\verification_ui\app.py
```

## Live Control

The launcher opens with **Sanal kart** and **ESP32**. Choose a board and click **Canlı paneli aç**. Send **Reset**, wait for Idle, choose a mode and send **Start**. Use **Stop** before changing modes. After a fault, clear the cause, then send Reset and Start again.

- **Hold** sends the slider's height as an M4 target.
- **Wave** sends a sinusoidal M4 target when you press **Dalgayı çalıştır**. The demo uses a 500 mm centre, 100 mm amplitude and 0.2 Hz frequency.

For Hold and Wave on the ESP32, connect the board's USB data cable and the M1 USB–UART adapter. See the [module wiring and configuration](../README.md#hil-with-the-real-board) for the two connections and their COM ports.

For the M5 game integration, use M3 in Hold and send `SET target_mm` through the M5 gateway. Run this check with M5 as the sole target sender, since the live panel simulates an M4 target stream. Read the height used by M3 from `status.h_used_mm`. M5 can send `Stop` to end the run.

**Live PID / parameters** sends actual SET commands through the existing M5 stand-in. Try Kp 2.2, then 999, then **Test read-only rejection**. The table shows the board’s ACK and applied value when present. Closing the live plot saves session evidence under `reports/generated/`.

To open the full Verification Center, including the test laboratory, requirements, saved evidence and execution logs, use:

```powershell
.\.venv\Scripts\python.exe .\verification_ui\app.py --advanced
```

## Test Laboratory

**Explore scenarios** shows the inputs for the selected scenario, including units and allowed ranges. The frame drop field is a fraction, so 0.05 means 5%. Select a preset, edit its values, or use **Reset defaults**. The step preset replays official inputs as an exploration.

**Fixed verification suites** runs the separate software gate, virtual safety and performance batches, and configured ESP32 HIL tools. Acceptance limits are fixed. ESP32 HIL requires the flashed board and stand-in peripherals with the real rig disconnected.

## Requirements, evidence and logs

The exact report produced by the command opens at completion. A report shows source, working tree, inputs, timings, measurements, checks and available artifacts. Select a case in a suite to see its checks and traces. Explorations display fixed criteria for reference. Requirements displays saved individual verification checks for the selected dataset.

Evidence is saved under `reports/generated/`. At **Evidence and Graphs**, view a trajectory, fan-command timing, summary chart or saved report. Graphs use the simulator CSV; the requested RPM comes from the M3 command and the applied target comes from the M1 stand-in. ESP32 HIL plant quantities also come from the simulator. Older reports can lack CSVs and newer fields. **Execution Logs** displays commands, progress and exit codes. Allow a running test to finish or close the live plot before exiting the Center.

# M3 Verification Center

From the module directory on Windows, use the existing virtual environment. Virtual runs compile the shared C control core and require GCC on PATH. The interface uses Tk and Matplotlib.

```powershell
.\.venv\Scripts\python.exe .\verification_ui\app.py
```

## Live Control

Choose **Virtual board** and open live control. The launcher waits for operator commands. Send **Reset**, then **Start**. Change the M4 stand-in target and use **Stop** to return to Idle. After a fault, clear the injected cause, then send Reset and Start again.

**Live PID / parameters** sends actual SET commands through the existing M5 stand-in. Try Kp 2.2, then 999, then **Test read-only rejection**. The table shows the board’s ACK and applied value when present. The initial entry is a suggested value. Close the live plot to save the session and open its evidence.

## Test Laboratory

**Explore scenarios** shows the inputs for the selected scenario, including units and allowed ranges. The frame drop field is a fraction, so 0.05 means 5%. Select a preset, edit its values, or use **Reset defaults**. The step preset replays official inputs as an exploration.

**Fixed verification suites** runs the separate software gate, virtual safety and performance batches, and configured ESP32 HIL tools. Acceptance limits are fixed. ESP32 HIL requires the flashed board and stand-in peripherals with the real rig disconnected.

## Requirements, evidence and logs

The exact report produced by the command opens at completion. A report shows source, working tree, inputs, timings, measurements, checks and available artifacts. Select a case in a suite to see its checks and traces. Explorations display fixed criteria for reference. Requirements displays saved individual verification checks for the selected dataset.

Evidence is saved under `reports/generated/`. At **Evidence and Graphs**, view a trajectory, fan-command timing, summary chart or saved report. Graphs use the simulator CSV; the requested RPM comes from the M3 command and the applied target comes from the M1 stand-in. ESP32 HIL plant quantities also come from the simulator. Older reports can lack CSVs and newer fields. **Execution Logs** displays commands, progress and exit codes. Allow a running test to finish or close the live plot before exiting the Center.

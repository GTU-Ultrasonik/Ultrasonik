# M3 Verification Center V0.3

Copy this entire `verification_ui` folder into `modules/m3-control-firmware/` on a feature branch based on main after PR #42 (baseline `2354d6a`). Replace only V0.2 files inside this folder. Existing `src`, `standins`, `tests`, `reports`, and `config` are not edited. No new pip dependencies beyond the module requirements, Tk and GCC.

```powershell
python verification_ui/app.py
```

## Live demo
- Virtual board is the default. `Open live demo` launches the original HIL tool unchanged.
- `Manual demo + live PID parameters` launches the original panel with an additional button at the bottom right, **Live PID / parameters**. The new window sends SET messages via the existing HIL Operator, uses its real request IDs, and records actual ACKs or unconfirmed responses after 500 ms. It never directly writes controller memory. Existing slider is still the M4 target stand-in. Start/Stop/Reset and fault switches remain in the original panel. The extension subclasses Operator and wraps `_panel` in its own Python process; these are internal APIs and changes in future versions of the simulator may need adaptation.
- Start with virtual mode. Example: change Kp from requested 1.8 to 2.2, observe accepted ACK and change target 500 to 600 mm. Enter Kp 999 to demonstrate firmware out-of-range rejection. `Test read-only rejection` sends the current absolute maximum (6000 RPM), which firmware must reject; it is not an editable safety control. Initial input 1.8 is a suggested value, not readback. Only ACKs confirm applied values. The parameter commands and ACKs are recorded in `reports/generated/parameter_commands_* .log` (without the space).
- ESP32 HIL requires latest firmware, configured ports and simulated peripherals. Never connect the physical rig or real blowers while using these tools. This extension has not been tested on real ESP32.

## Verification and evidence
- Existing software and board test launchers remain unchanged. Existing report exit-code and timing caveats are not fixed by this package.
- Virtual safety batch: 110 runs (20 each camera loss, bridged-only, repeated frame, M2 session restart; 10 each M1 fault, E-stop, fan-state loss). Uses new HIL scenarios already merged in PR #42. Checks fault/disable times from injection and, in virtual mode, from last valid input for timeout cases; also checks zero output, no re-enable, correct fault cause, and recovery. Strict fan-state threshold is 100 ms. Raw fallback remains covered by existing native tests.
- Virtual performance batch: hold at 300/500/700 mm, step, three model scales, network target delay, command validation, 600 simulated seconds of timing. P2P checks follow the existing conservative runner, not identical to the documentation's ± oscillation. Model scales do not replace independent coefficient corners. Timing is virtual; physical UART timing remains separate.
- Each batch writes JSON and a Markdown summary with commit, dirty-tree indicator, seeds, measurements and checks, while the existing HIL simulator writes CSV. Evidence & graphs previews CSV, timing, safety batch worst-case plots, PNG and original reports. Performance batches show measured error and step graphs against limits. No sample evidence is bundled. Requirements tab shows individual checks for a selected dataset; native and CI evidence are still viewed in the report browser; missing evidence is not a PASS. Results are not full requirement certification.
- This UI does not modify or replace the existing test runner or plot files. Original hardcoded scripts remain; use evidence viewer for dynamically read plots. No new tests are silently treated as firmware verification.

## UI self-tests
```
python verification_ui/test_verification_ui.py
```
Seven helper/bridge tests are provided. V0.3 must be validated against the updated clone on Windows; the full batch and physical hardware were not run during packaging. Validate on your clone before committing. Do not treat UI smoke tests as firmware tests.

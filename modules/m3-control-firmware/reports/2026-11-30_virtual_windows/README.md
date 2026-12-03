# M3 Verification Report — 2026-11-30

## Test Environment

- Operating system: Windows
- Verification level: Software / Virtual HIL
- Verification Center: V0.3
- Physical rig: Not tested

## Results

| Test suite | Result |
|---|---|
| Native C tests | 111/111 PASS |
| Python tests | 24/24 PASS |
| Safety scenarios | 110/110 PASS |
| Performance scenarios | 10/10 PASS |
| Verification UI unit tests | 7/7 PASS |
| ESP32 firmware builds | 2/2 SUCCESS |

## Key Measurements

- Step response overshoot: 39.9 mm
- Settling time: 3.45 s
- Worst nominal hold MAE: 0.19 mm
- Worst robustness MAE: 2.47 mm
- Maximum network target error: 2.11 mm
- Maximum virtual fan command interval: 10 ms
- Fan command sequence errors: 0
- CRC errors: 0
- Height timeout: 200 ms from last valid measurement
- Fan state timeout: 100 ms from last valid message

## Reproduction

From modules/m3-control-firmware:

    python tests/run_all.py
    python verification_ui/test_verification_ui.py
    python verification_ui/app.py

Run the safety and performance batches from the Verification Center.

## Limitations

All measurements in this report are from virtual simulation.
The latest firmware requires separate physical ESP32 verification.
Physical levitation and full module integration are not verified.
Linux verification of the new UI and extended batches is pending.

# M2 — Vision and Height Estimation

**Team:** Ömer Faruk Gedikli, Hamdi Enes Taşınma, Rüya Koçak, Yusuf Batuhan Işık

**Stack:** Python 3.11+, OpenCV, NumPy; pyserial for the link to M3; matplotlib for the report and the live view.

**Status:** all S-level requirements (R2.2, R2.4–R2.13) pass on synthetic videos with known ball positions, on
Windows and Linux (`python tests/run_all.py` in CI, commit 089e545:
[reports/2026-11-30_ci](reports/2026-11-30_ci/)), and on macOS during development.
**Not run:** the B tests R2.1 (60 fps with manual exposure, camera delay) and R2.3 (calibration rod), and the live
camera part of R2.13: they need the camera (`tools/bench_camera.py` is ready for them). Results are simulated,
not measured on the rig.

## Interface
- Inputs: camera frames (UVC, 640 × 480, ≥ 60 fps), `command` (UDP 5003, M5), calibration marks on the tube.
- Outputs: `height` every frame — binary frame to M3 over serial and JSON over UDP to M5 / the M1 tool;
  `ack` per command; `config/calibration.json`.
- Shared protocol: [shared/contract](../../shared/contract/) is still a draft (issue #1). **The height payload
  layout (`src/m2vision/contract.py`) and the JSON field names are provisional and local to M2.** The binary
  layout is the same one M3 already decodes (`CT_HEIGHT` in M3's `m3_contract.h`); the golden frames in
  `fixtures/height_vectors.json` were checked once against M3's own decoder. No shared file is changed.

| Field (serial, little-endian) | Type | Meaning |
|---|---|---|
| raw_mm | int16 | raw height (0 when invalid) |
| filt_mm | int16 | filtered height at the capture time (delay compensated) |
| vel_mm_s | int16 | filtered velocity |
| flags | uint8 | 0x01 raw valid · 0x02 filtered valid · 0x04 bridged |
| frame_no | uint32 | frame number |
| capture_us | uint64 | capture time, µs, camera (monotonic) clock |
| fps_x10 | uint16 | frame rate over the last second × 10 |

## How it works

```
grabber thread          detection thread                         estimation + sending thread
camera → newest frame → mark check → frame rate → detection   →  Kalman (2 filters, blend)  → serial frame to M3
(older ones skipped)     (start, 1/min)  (1 s)     → calibration    gate · bridge ≤ 5 fr/80 ms → UDP JSON to M5
                                                   → plausibility    delay shift              command thread: UDP 5003 → ack
```

- **Newest frame only** (`capture.py`): the grabber reads continuously into a one-place slot; detection always
  takes the newest frame, so a slow moment skips frames instead of working on 50–80 ms old ones.
- **Detection** (`detect.py`): only the strip around the tube is processed. "Whiteness" = the smallest colour
  channel, so coloured LEDs and their reflections never look like the white ball. Threshold, 5 px opening (removes
  thin glare streaks), the contour of the expected size and roundness, sub-pixel centre from intensity-weighted
  moments. No ball or two candidates → invalid frame.
- **Calibration** (`calibration.py`): a 2nd-order fit of height against column through the 11 marks, then the
  parallax factor (D + 23 mm) / D around the optical axis. The marks are checked at start and once a minute;
  moved marks → only invalid data until `recalibrate`.
- **Plausibility** (`estimator.py`): outside the tube or a jump > 60 mm per frame → rejected (three consistent
  readings elsewhere are accepted as the new position). Frame rate < 55 fps over 1 s → all invalid.
- **Estimator** (`estimator.py`): the two-state (height, velocity) Kalman filter on the real capture times,
  innovation gate, bridging of up to 5 frames and 80 ms (flagged, never marked as real), restart after longer gaps,
  and the shift forward by the camera delay. A single fixed-gain filter cannot both smooth a still ball to half its
  noise (R2.5) and follow a 0.5 Hz ±15 cm wave within 5 mm (R2.4), so the same filter runs twice: an agile one and
  one at the chosen strength; the output moves to the agile estimate when the two disagree by more than a few mm.
  `filter_strength` 0 = agile only, 1 = smoothest.
- **Failures**: an estimator exception is caught (raw keeps flowing, filtered invalid, filter restarts). The
  supervisor restarts the whole program within 2 s; the new program has a new session id.

## Layout
| Path | Contents |
|---|---|
| `src/m2vision/` | The program: `pipeline.py` (core + threads), `detect.py`, `calibration.py`, `estimator.py`, `capture.py`, `contract.py`, `synth.py`, `supervisor.py`, `view.py`, `__main__.py` |
| `tests/` | pytest, one file per requirement (`test_R2_8_gaps.py` → R2.8); `run_all.py` is the single command (R2.13) |
| `standins/` | Plays the partners: `serial_receiver.py` (M3), `udp_receiver.py` (M5 / M1 tool), `command_sender.py` (M5) |
| `tools/` | `m2.py` (run without PYTHONPATH), `bench_camera.py` (B tests R2.1, R2.3) |
| `config/` | `m2_config.example.json` (copy to `m2_config.json`, not committed), `camera_profiles/<system>.json` |
| `fixtures/` | `height_vectors.json` (golden frames); synthetic videos are generated, not committed |
| `reports/` | Curated reports; `reports/generated/` is local output and not committed |

## Install, run and test (Windows and Linux)
From this folder (Python 3.11+):

```
python -m pip install -r requirements.txt
python tests/run_all.py                                   # all S tests + report with plots
```

The report goes to `reports/generated/report_<os>_<time>.md`: commit and environment, every requirement with its
tests and result, each measured value against its limit, and the raw-against-filtered plots
(`reports/generated/plots/`). CI: `.github/workflows/m2-vision-estimation.yml` runs the same command on
`ubuntu-latest` and `windows-latest`.

### Running the program
```
python tools/m2.py run --source synth:wave,glare,flicker --view      # no camera: synthetic video, live plots
python tools/m2.py run --source camera --status                       # live camera (calibrates from the marks)
python tools/m2.py calibrate                                          # recalibrate from the marks, save config/calibration.json
python tools/m2.py supervise -- --source camera                       # with the restart supervisor
python tools/m2.py synth wave --glare                                 # write fixtures/videos/*.avi + ground-truth CSV
python tools/m2.py run --source video:fixtures/videos/wave_glare_60fps.avi --view
```
Outputs come from the config (`outputs.serial_port`, `outputs.udp_targets`); `--serial COM7` and
`--udp 127.0.0.1:5010` override them. Stand-ins in a second terminal:
```
python standins/udp_receiver.py --port 5010                           # plays M5: prints / logs every height
python standins/serial_receiver.py --port COM8                        # plays M3 (other end of a serial pair)
python standins/command_sender.py set filter_strength 0.5             # plays M5: one command, prints the ack
python standins/command_sender.py recalibrate
```

### Bench tests with the camera (B)
```
python tools/bench_camera.py fps --seconds 300     # T2.1: average >= 60 fps, no second < 55 fps
python tools/bench_camera.py rod                   # T2.3: ten rod heights, each within 10 mm
M2_CAMERA=1 python -m pytest tests/test_R2_13_portable.py   # the camera opens with its profile
```
Camera profiles differ per system (exposure units: log2 s on Windows MSMF, 100 µs on Linux V4L2); confirm
the values in `config/camera_profiles/` when the camera arrives. The LED camera-delay measurement (T2.1) is not
written yet; until then `estimator.camera_delay_ms` is a provisional 30 ms.

## Demo, December 4 (Section 5.6)
1. `python tests/run_all.py` — all S tests, report and plots (the CI run shows the same on Windows and Linux).
2. `python tools/m2.py run --source synth:wave,glare,flicker --view` — raw against filtered against the true height, live.
3. Gap, glare, plausibility and failure tests: the plots in `reports/generated/plots/` (R2.6, R2.7, R2.8, R2.10);
   live: `python tools/m2.py supervise -- --source synth:hold --view`, close the window → restarted.
4. Live settings: `standins/command_sender.py` while the program runs.
5. If the camera has arrived: `tools/m2.py run --source camera --view`, `tools/bench_camera.py fps`, ball on the rod.

## Requirement traceability
| Req | Level | Tests | Issue | State |
|---|---|---|---|---|
| R2.1 60 fps, camera delay | B | `tools/bench_camera.py fps` | #36 | not run (camera) |
| R2.2 newest frame, < 10 ms | S | `test_R2_2_newest_frame` | #8 | pass (p95 ≤ 1.1 ms, 120 fps feed) |
| R2.3 rod, 10 mm | B | `tools/bench_camera.py rod` | #36 | not run (camera) |
| R2.4 moving ball < 5 mm RMS | S | `test_R2_4_accuracy` | #9 | pass (wave 1.4, step 0.5 mm) |
| R2.5 filtered < half raw spread | S | `test_R2_5_smoothing` | #9 | pass (0.21) |
| R2.6 glare, LED display | S | `test_R2_6_glare_flicker` | #10 | pass (≤ 0.4 % invalid, 0 wrong) |
| R2.7 impossible readings | S | `test_R2_7_plausibility` | #10 | pass (200/200 rejected) |
| R2.8 gaps | S | `test_R2_8_gaps` | #9 | pass (wave bridged ≤ 9.8 mm; invalid after 85 ms) |
| R2.9 moved camera, no ball, low fps | S | `test_R2_9_invalid` | #8 | pass |
| R2.10 delay compensated | S | `test_R2_10_delay` | #9 | pass (lag 0.3 ms with a 40 ms delay) |
| R2.11 live settings, ack | S | `test_R2_11_commands` | #11 | pass (ack ≤ 20 ms) |
| R2.12 failures, restart | S | `test_R2_12_recovery` | #11 | pass (restart ≤ 0.45 s) |
| R2.13 Windows and Linux | S | `tests/run_all.py`, CI, `test_R2_13_portable` | #12 | pass on Windows and Linux (CI) and macOS; live camera part not run |

Values from the CI run on Windows and Linux ([reports/2026-11-30_ci](reports/2026-11-30_ci/)); the report of each run is the evidence.

## Notes and open points
- The mark check runs at start and every `checks.mark_check_interval_s` (60 s, as documented). A camera knocked
  while running gives wrong-but-valid heights until the next check; a shorter interval is cheap (≈ 0.1 ms per check).
- The marks are found in a band beside the ball strip (`geometry.mark_band`): on the rig the tape marks must reach
  past the tube edge into that band. Both bands are set in the config.
- Synthetic sensor noise gives sub-millimetre raw noise; real noise will be larger. The filter settings
  (`estimator.*`) are provisional values to confirm with the camera (Section 11).

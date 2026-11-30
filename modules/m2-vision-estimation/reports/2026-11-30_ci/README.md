# M2 verification run — 2026-11-30, commit 089e545 (CI)

Produced by the GitHub Actions workflow `M2 vision estimation` on the push of commit `089e545` to `main`
(run 46446003533): `python tests/run_all.py` from `modules/m2-vision-estimation/`, once on `windows-latest`
(Windows 10, Python 3.11.9) and once on `ubuntu-latest` (Linux, Python 3.11.18), OpenCV 5.1.0, NumPy 2.4.6.

| | Windows | Linux |
|---|---|---|
| Tests (pytest) | 40 passed, 1 skipped | 40 passed, 1 skipped |
| S requirements R2.2, R2.4–R2.13 | PASS | PASS |
| R2.2 processing time p95 (limit 10 ms) | 1.03 ms | 0.93 ms |
| R2.4 filtered error RMS, wave / step (limit 5 mm) | 1.43 / 0.47 mm | 1.43 / 0.47 mm |
| R2.5 filtered / raw spread (limit 0.5) | 0.21 | 0.21 |
| R2.8 bridged error max, 0.5 Hz wave (limit 15 mm) | 9.8 mm | 9.8 mm |
| R2.10 lag with a 40 ms camera delay (limit 15 ms) | 0.25 ms | 0.25 ms |
| R2.11 ack time, worst (limit 200 ms) | 19.3 ms | 16.6 ms |
| R2.12 restart after the program is killed (limit 2 s) | 0.39 s | 0.45 s |

- `windows/report_windows_*.md`, `linux/report_linux_*.md`: requirement table, every measured value against its
  limit, every test case. `metrics_*.json`: the same measurements as data.
- `*/plots/`: raw against filtered against the true height (R2.4–R2.8, R2.10) and the R2.2 timing histograms.
- The accuracy values are identical on both systems (fixed random seeds, the same synthetic videos); only the
  timing values (R2.2, R2.11, R2.12) depend on the machine.

Level: **S only**, synthetic videos with known ball positions; results are simulated, not measured on the rig.
**Not run:** the B tests R2.1 and R2.3 and the live camera part of R2.13 (`test_R2_13_live_camera_opens_with_profile`,
the skipped test): the camera has not arrived.

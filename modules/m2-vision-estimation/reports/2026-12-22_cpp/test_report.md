# M2 test report

- 2026-12-22_18-30-51, linux, OpenCV 4.6.0, C++17
- **29 passed, 0 failed, 1 skipped** in 107 s
- Everything here runs on synthetic videos (level S). Nothing was measured with the real camera.

| Requirement | | Result |
|---|---|---|
| R2.1 | At least 60 fps with manual exposure; camera delay measured | not run here, needs the camera: `m2 bench fps` |
| R2.2 | Every frame processed in time; only the newest frame used | pass |
| R2.3 | Heights accurate on the rig (calibration rod, 10 mm) | not run here, needs the camera: `m2 bench rod` |
| R2.4 | Heights accurate on a moving ball (< 5 mm RMS) | pass |
| R2.5 | Filtered height much smoother than raw (< half the spread) | pass |
| R2.6 | Robust to light, glare and the LED display | pass |
| R2.7 | Physically impossible readings always rejected | pass |
| R2.8 | Short gaps bridged, long gaps reported | pass |
| R2.9 | Moved camera, no ball or low frame rate -> invalid | pass |
| R2.10 | Camera delay compensated (lag < 15 ms) | pass |
| R2.11 | Settings change live and are confirmed (ack < 200 ms) | pass |
| R2.12 | A failure never sends wrong data; restart < 2 s | pass |
| R2.13 | Runs alone; settings, profiles, serial output | pass |
| Contract | Messages are byte for byte those of the shared contract | pass |
| Hand | Hand mode: the ball goes to the height of a hand beside the tube | pass |

## Measured values

| Requirement | Measured | Value | Limit | |
|---|---|---|---|---|
| Contract | golden height frames compared | 3 frames | == 3 frames | ok |
| Contract | frames with other flags than the Python version, of 480 | 0 frames | == 0 frames | ok |
| Contract | filtered height against the Python version, largest | 2.274e-13 mm | < 1e-06 mm | ok |
| Contract | velocity against the Python version, largest | 5.969e-12 mm/s | < 1e-06 mm/s | ok |
| R2.2 | processing time, 95th percentile, 120 fps | 0.1353 ms | < 10 ms | ok |
| R2.2 | frames taken while a newer one existed | 0 % | <= 1 % | ok |
| R2.2 | wait from arrival to processing, 95th percentile (one period: 8.33 ms) | 0.1499 ms | <= 8.33 ms | ok |
| R2.2 | frames skipped instead of queued | 38 frames | >= 1 frames | ok |
| R2.4 | filtered error, wave | 1.432 mm RMS | < 5 mm RMS | ok |
| R2.4 | frames with a valid filtered height, wave | 100 % | >= 95 % | ok |
| R2.4 | filtered error, step | 0.4676 mm RMS | < 5 mm RMS | ok |
| R2.4 | frames with a valid filtered height, step | 100 % | >= 95 % | ok |
| R2.5 | filtered spread / raw spread | 0.1896  | < 0.5  | ok |
| R2.6 | invalid frames, wave | 0 % | < 5 % | ok |
| R2.6 | wrong valid readings (more than 10 mm off), wave | 0 frames | == 0 frames | ok |
| R2.6 | invalid frames, step | 0.1754 % | < 5 % | ok |
| R2.6 | wrong valid readings (more than 10 mm off), step | 0 frames | == 0 frames | ok |
| R2.6 | invalid frames, hold_on_spot | 0 % | < 5 % | ok |
| R2.6 | wrong valid readings (more than 10 mm off), hold_on_spot | 0 frames | == 0 frames | ok |
| R2.7 | impossible readings accepted of 200, hold | 0 readings | == 0 readings | ok |
| R2.7 | filtered height against the run without them, largest, hold | 0.004883 mm | < 3 mm | ok |
| R2.7 | filtered error, hold | 0.02143 mm RMS | < 5 mm RMS | ok |
| R2.7 | impossible readings accepted of 200, wave | 0 readings | == 0 readings | ok |
| R2.7 | filtered height against the run without them, largest, wave | 1.633 mm | < 3 mm | ok |
| R2.7 | filtered error, wave | 1.628 mm RMS | < 5 mm RMS | ok |
| R2.8 | error while bridging, largest, hold | 0.005983 mm | < 5 mm | ok |
| R2.8 | long gap: invalid after the last real reading, hold | 84.81 ms | <= 100 ms | ok |
| R2.8 | most bridged frames in one gap, hold | 4 frames | <= 5 frames | ok |
| R2.8 | error while bridging, largest, slow | 0.7192 mm | < 5 mm | ok |
| R2.8 | long gap: invalid after the last real reading, slow | 84.81 ms | <= 100 ms | ok |
| R2.8 | most bridged frames in one gap, slow | 4 frames | <= 5 frames | ok |
| R2.8 | error while bridging, largest, wave | 9.657 mm | < 15 mm | ok |
| R2.8 | long gap: invalid after the last real reading, wave | 84.81 ms | <= 100 ms | ok |
| R2.8 | most bridged frames in one gap, wave | 4 frames | <= 5 frames | ok |
| R2.9 | valid outputs, camera moved before the start (3 directions) | 0 frames | == 0 frames | ok |
| R2.9 | valid raw heights with the camera in its place | 100 % | >= 99 % | ok |
| R2.9 | camera moved while running: found after (checked every 0.5 s here) | 366.9 ms | <= 517 ms | ok |
| R2.9 | valid outputs after that | 0 frames | == 0 frames | ok |
| R2.9 | valid outputs without a ball | 0 frames | == 0 frames | ok |
| R2.9 | valid outputs at 30, 45 and 52 fps (floor: 55) | 0 frames | == 0 frames | ok |
| R2.10 | lag without compensation, 40 ms camera delay (for comparison) | 40 ms | > 25 ms | ok |
| R2.10 | lag with compensation | 0.25 ms | < 15 ms | ok |
| R2.11 | time to the ack, longest | 15.77 ms | <= 200 ms | ok |
| R2.12 | forced estimator errors handled | 13 errors | == 13 errors | ok |
| R2.12 | killed program sends heights again (new session) after | 0.3025 s | <= 2 s | ok |
| R2.13 | heights decoded by M3's decoder, 2 s at 60 fps | 120 frames | >= 100 frames | ok |
| Hand | height of the hand, largest error (9 hands, 150 to 850 mm) | 1.788 mm | < 15 mm | ok |
| Hand | frames in which the hand was missed | 0 % | < 1 % | ok |
| Hand | error of the ball's height with a hand beside the tube | 1.438 mm RMS | < 5 mm RMS | ok |
| Hand | invalid frames of the ball with a hand beside the tube | 0 % | < 5 % | ok |
| Hand | frames in which something else was taken for a hand (4 videos) | 0 frames | == 0 frames | ok |
| Hand | height of the hand in front of a grey object, after learning the background | 1.461 mm | < 15 mm | ok |
| Hand | targets per second while the hand moves | 9 1/s | <= 10.5 1/s | ok |
| Hand | ball beside a still hand, largest distance (simulated ball) | 0.9408 mm | < 15 mm | ok |
| Hand | ball after the hand has gone, largest distance from its last height | 0.7752 mm | < 15 mm | ok |
| Hand | last target M4 got, distance from the hand | 1 mm | < 10 mm | ok |

## Tests

| Requirement | Test | Result | |
|---|---|---|---|
| Contract | height frames are the golden bytes | PASS |  |
| Contract | JSON messages fit the contract's tables | PASS |  |
| Contract | estimator gives the Python version's numbers | PASS |  |
| R2.2 | only the newest frame, in time | PASS |  |
| R2.4 | moving ball, wave | PASS |  |
| R2.4 | moving ball, step | PASS |  |
| R2.5 | filtered height is smoother | PASS |  |
| R2.6 | glare and LED display, wave | PASS |  |
| R2.6 | glare and LED display, step | PASS |  |
| R2.6 | ball rests on the glare spot | PASS |  |
| R2.7 | impossible readings, still ball | PASS |  |
| R2.7 | impossible readings, wave | PASS |  |
| R2.8 | gaps, still ball | PASS |  |
| R2.8 | gaps, slow ball | PASS |  |
| R2.8 | gaps, wave | PASS |  |
| R2.9 | camera was moved | PASS |  |
| R2.9 | no ball, slow camera | PASS |  |
| R2.10 | camera delay is compensated | PASS |  |
| R2.11 | live settings and acks | PASS |  |
| R2.12 | estimator fails, raw height goes on | PASS |  |
| R2.12 | killed program comes back | PASS |  |
| R2.13 | settings, camera profiles, saved calibration | PASS |  |
| R2.13 | serial output, read like M3 does | PASS |  |
| R2.13 | live camera opens | SKIP | needs the camera (set M2_CAMERA=1) |
| Hand | height of the hand | PASS |  |
| Hand | the hand does not disturb the ball | PASS |  |
| Hand | other things are not taken for a hand | PASS |  |
| Hand | background that is not black | PASS |  |
| Hand | rules for the target | PASS |  |
| Hand | the ball goes to the hand, whole program | PASS |  |

## Plots

![R2_4_wave](plots/R2_4_wave.png)

![R2_4_step](plots/R2_4_step.png)

![R2_5_still](plots/R2_5_still.png)

![R2_6_wave](plots/R2_6_wave.png)

![R2_6_step](plots/R2_6_step.png)

![R2_6_hold_on_spot](plots/R2_6_hold_on_spot.png)

![R2_7_hold](plots/R2_7_hold.png)

![R2_7_wave](plots/R2_7_wave.png)

![R2_8_hold](plots/R2_8_hold.png)

![R2_8_slow](plots/R2_8_slow.png)

![R2_8_wave](plots/R2_8_wave.png)

![R2_10_delay](plots/R2_10_delay.png)

![hand_height](plots/hand_height.png)

![hand_follow](plots/hand_follow.png)


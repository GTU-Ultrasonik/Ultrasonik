# R4.6 on the real rig: the model against flights it has not seen

| | |
|---|---|
| Requirement | R4.6: on runs kept back from the fit, the predicted height is within 5 cm RMS over 2 s |
| Level | R (measured on the rig) |
| Result | **20.9 mm RMS: pass** (84 runs kept back of 253) |
| Data | six flights of 30 December 2026, brushless motor, cap on the tube: `../2026-12-30_rig_flights.tar.gz` |
| Model | `config/rig_model.json` |
| Test | "R4.6 the fitted model predicts runs it has not seen" in `tests/test_m4.cpp`, part of every CI run |
| Commit | 9b86670 |
| Environment | Ubuntu 24.04, gcc 13.3; the same test runs on Windows in the CI |

## How it is measured

`m4 rig-log` cuts the flights into runs of 5 s. Every third run is kept back, the model is fitted to the
others. Then the model flies the runs kept back, 2 s at a time: it gets the height and the velocity of the
ball at the start and after that only the throttle that M1 applied. Its height is compared with the one
that the camera measured. Nothing corrects it on the way, unlike the ghost ball.

![Measured and predicted heights of three of the 168 windows](prediction.png)

The three windows are not chosen by hand: sorted by their error they are the middle one, the one that
90 % are better than, and the worst.

| Windows of 2 s | |
|---|---|
| all 168 together | 20.9 mm RMS |
| middle one | 15 mm |
| 95 % are better than | 38 mm |
| worst | 58 mm (a sine of 60 cm in 2 s; two windows are above 50 mm) |

## Does it depend on which runs are kept back?

Keeping back another third of the runs gives 21.6 and 21.7 mm. A harder test leaves out a whole flight:
the model is fitted to the other five and has never seen a run of the one it predicts.

| Flight | What was flown | Length | Error |
|---|---|---|---|
| 20:04 | steps, then holding 80 cm for two minutes | 170 s | 15.6 mm |
| 20:35 | steps and holding | 116 s | 12.2 mm |
| 20:46 | sines of 10 and 15 cm, 3 s and 2 s | 225 s | 17.6 mm |
| 20:52 | a sine of 10 cm, 2 s | 118 s | 22.8 mm |
| 21:48 | the height of a hand | 106 s | 24.5 mm |
| 21:02 | sines between 20 and 80 cm, 3 s down to 1.8 s | 500 s | 93.3 mm |

The last line shows a limit of the data, not of the model: this is the only flight that uses the whole
throttle. Without it the fit cannot see how strongly the throttle acts on the air and takes the textbook's
value. So a dataset for the fit needs one flight with fast sines (`sinir 30 50` on the board).

## What the numbers say

| | Fitted | |
|---|---|---|
| `hover_rpm` | 2004 | the throttle that carries the ball, 1100.2 us |
| `throttle_gain` | 0.43 | 1 % more throttle gives 0.43 % more air |
| `moving_loss_at_1_m_s` | 0.070 | a ball that moves at 1 m/s, up or down, gets 7 % less air |
| `tau_bottom_s` | 0.14 s | the lag from the throttle to the ball |
| `terminal_velocity_mm_s` | 6282 | the air slows a ball that moves in the tube only a little |

The loss grows with the square of the ball's speed. The likely reason: the ball fills most of the tube, so
a moving ball pushes the air of the whole tube like a piston.

The fit still finds a height error 14 times the noise of the camera: the throttle that carries the ball
drifts during a flight, and the model takes it as constant. The ghost ball learns that drift. On the same
six flights it is 14.6 mm off the measured ball (6.6 mm while holding, 18.5 mm in the fast sines) and never
has to start again.

## Reproduction

```
cmake --workflow --preset default
tar xf reports/archive/2026-12-30_rig_flights.tar.gz -C data
build/m4 rig-log data/2026-12-30_rig_flights/*.log
build/m4 fit --dataset data/rig_dataset.csv
```

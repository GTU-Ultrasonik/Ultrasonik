# M2: Vision and Height Estimation

**Team:** Ömer Faruk Gedikli, Hamdi Enes Taşınma, Rüya Koçak, Yusuf Batuhan Işık

**Stack:** C++17 and OpenCV. Nothing else is needed to build, run or test it.

M2 finds the ball in the camera's picture and sends its height 60 times a second. In **hand mode** it also
finds a hand beside the tube, and the ball goes to the height of the hand.

**Status:** all tests of level S pass on synthetic videos (Ubuntu 24.04, [report](reports/2026-12-22_cpp/test_report.md)).
The real camera (PS3 Eye, Ubuntu) gives 60.02 fps over 5 minutes, no second
below 59 ([report](reports/2026-12-22_camera/bench_fps_300s.md)).
It finds the real ball in the real tube ([first run](reports/2026-12-23_first_ball/bench_ball.md)).
**Not run yet:** the camera delay (second half of R2.1), R2.3 (calibration rod) and hand mode with a real hand. The Windows build is prepared but has not been run.

## Build and test

Needs CMake 3.25+, a C++17 compiler and OpenCV 4 or newer.

```
sudo apt install cmake g++ libopencv-dev          Ubuntu
brew install cmake opencv                         macOS

cmake --workflow --preset default                 configures, builds and runs the tests (about 2 minutes)
```

The report with every measured value and the plots is `reports/generated/test_report.md`.
`build/test_m2 R2.8` runs the tests of one requirement.

## Run

The program is `build/m2`; `m2 help` lists every option, `m2 synth` every synthetic scenario.

```
build/m2 run --source synth:wave,glare,flicker --view      no camera: synthetic video
build/m2 run --source synth:follow,hand --hand --view      hand mode without a rig: a simulated ball follows
build/m2 run --view                                        the camera
build/m2 supervise --view --hand                           the camera, hand mode, restarted if it ever stops
build/m2 receive udp 5010                                  plays M5: prints the heights
build/m2 send hand_follow 1                                plays M5: hand mode on
```

The window puts a black dot with a white ring and a number on every calibration mark it finds in the current picture ("marks
now: 10 of 10"), so a wrong or doubled mark is seen at once.

The marks are found by their yellow colour (`mark_yellow`), not by their brightness, and the levels for the ball and the
hand follow the light. On two recordings of the rig (30 December 2026, lamps near and far, 209 pictures, the window's
drawings removed) all 10 marks and the ball were found in every picture with the same settings.

Keys in the window: `h` hand mode, `c` calibrate, `b` learn the empty background, `+` `-` threshold, `s` save a
picture, `q` quit. Own settings go into `config/m2_config.json` (not committed); it needs only the values that
differ from `config/m2_config.example.json`.

### First time with the camera

```
build/m2 run --view                                look at the picture: tube inside the green box, marks inside the yellow one
build/m2 bench ball                                without any marks: is the ball seen? (orange circle in the window)
build/m2 calibrate                                 11 marks must be found; saves config/calibration.json
build/m2 bench fps --seconds 300                   T2.1: average at least 60 fps, no second below 55
build/m2 bench delay --port /dev/ttyUSB0           T2.1: camera delay, see below
build/m2 bench rod                                 T2.3: ball on the calibration rod, ten heights
build/m2 bench hand                                hand beside a ruler, five heights
```

The PS3 Eye is found by its Linux driver (`ov534`) and gets its own profile, `config/camera_profiles/ps3eye.json`. The
driver offers YUYV and at most 60 fps at 640 x 480. Exposure and gain in the profile are start values.
Its white balance stays automatic, because the driver has no manual one. The camera keeps the settings after M2 has
ended; other programs get the automatic ones back with
`v4l2-ctl -d /dev/video2 -c auto_exposure=0,gain_automatic=1` (or after unplugging it).

Turn the camera by 90 degrees and the lens to the blue dot (wide). It is turned the right way when the picture in M2's
window stands upright.

### Camera delay (LED test, T2.1)

Needs a spare ESP32, an LED and a resistor of 220 to 330 ohm: GPIO 4, resistor, long leg of the LED; short leg to GND.

```
cd firmware/led_delay && pio run -t upload         once, with the board on USB
build/m2 bench delay --port /dev/ttyUSB0           about a minute; nothing may move
```

Put the LED where the tube is (inside the green box of the window), because the camera reads its rows one after the
other. The test finds the LED by itself, switches it 320 times and passes when 20 repetitions agree within 5 ms. It
prints the line for `config/m2_config.json`.

### Connecting M3

M3's ESP32 takes the heights on its **own USB port**: one USB cable from the laptop to the board, no adapter and no
breadboard. With two boards on the laptop, `ls -l /dev/serial/by-id/` tells them apart.

```
build/m2 run --source synth:wave,h=500,amp=100,freq=0.2 --serial /dev/ttyUSB0      first without the camera
build/m2 run --view --serial /dev/ttyUSB0                                          then with it, after `m2 calibrate`
```

Without a calibration every height is invalid, and M3 does not start the blowers. M2 opens the port with DTR and RTS off,
so the board does not restart when M2 starts. Tried with M3's virtual board (`m3_fake_board`): all heights arrive, and M3
asks M1 for more speed when the ball is below the target and for less when it is above.

## How it works

```
grabber thread         detection thread                              sending thread
camera -> newest   ->  mark check -> frame rate -> ball -> height -> Kalman filters -> serial frame to M3
frame only                                      -> hand -> height -> follower       -> UDP to M5; target to M4
```

- **Ball** (`detect`): whiteness (smallest colour channel) inside the strip of the tube, threshold, opening, the one
  round shape of the right size, its centre weighted by brightness.
- **Calibration** (`calibration`): height against column through the 11 marks, corrected for the ball being 23 mm behind
  them. The marks are looked at every minute; when they have moved, everything is invalid until the next calibration.
- **Checks and estimator** (`estimator`): impossible jumps are refused; two Kalman filters (height, velocity), a smooth
  one and a fast one; gaps of up to 5 frames and 80 ms are bridged and flagged; the camera delay is added.
- **Hand** (`hand`): see below.

### Hand mode

The hand is held flat, **palm down**, beside the tube on the side **without the marks**, in front of the black background.
The camera sees it from its edge, as a bright bar. M2 takes the 60 mm nearest to the tube (the fingers) and measures the
middle of the bar there, so a sloping arm does not matter. No trained model is needed.

- Bright shapes that reach the upper or lower end of the zone (floor, wall) are never taken for a hand. Still, everything
  behind and under the hand should be matte black: a hand in front of a bright wall cannot be told from it.
- The ball starts to follow after the hand has been seen for 15 frames (a quarter of a second).
- When the hand goes away, the ball stays at the last height.
- The target stays between 100 and 900 mm and changes at most 10 times a second.
- The target goes to **M4** as its normal setting `centre_mm` (UDP 5006), after one `mode hold`. M4 makes a smooth path to
  it and refuses what the ball cannot follow. Nothing in M3, M4 or M5 had to change, and all their limits still hold.
- Measured against M4's real `m4 trajectory` program: every command accepted, M4's target follows the hand 1.2 s later.
- The dashboard's height slider sets the same `centre_mm`: do not move it while hand mode is on.

The hand should be as far from the camera as the tube. 10 cm nearer makes an error of about 10 % of its distance
from the middle height (500 mm). A bare hand or a light glove works; a black glove does not.

**For M5, to agree:** the contract names only M5 as the sender of `command`; M2 now also sends it to M4. The switch `hand_follow` (0 or 1) is
taken by M2 on port 5003 but is not in the contract, so the dashboard has no button for it yet. In hand mode the `height`
JSON carries the extra fields `hand_mm`, `hand_valid`, `hand_target_mm` and `hand_reason`; receivers may ignore them.

## Interface

- In: camera frames; `command` on UDP 5003 (`threshold`, `filter_strength`, `hand_follow`, `recalibrate`).
- Out: `height` for every frame, as a 33-byte serial frame to M3 and as JSON to M5; one `ack` per command; in hand mode
  `command` to M4. Formats: [shared/contract](../../shared/contract/protocol.md).

## Code

Read the files in this order; each header starts with what the part does.

| File | What is in it |
|---|---|
| `src/pipeline` | the way from a frame to a message, and the threads |
| `src/capture` | camera, video file, synthetic source; newest frame only |
| `src/detect`, `src/calibration`, `src/estimator` | ball, pixels to mm, filters |
| `src/hand` | the hand and the target it gives |
| `src/synth` | synthetic videos with a known ball and hand |
| `src/messages`, `src/config`, `src/common`, `src/platform` | messages, settings, small tools, what differs between systems |
| `src/view` | the window |
| `src/main`, `src/bench` | the commands of the program, the tests with the camera |
| `standins/` | plays M2's partners: M3, M4, M5 |
| `src/delay`, `firmware/led_delay/` | the LED test of the camera delay and its ESP32 program |
| `contract/` | the contract's C library, copied from M5 |
| `tests/` | `test_m2.cpp`: one group per requirement; `report.cpp`: the report |

## From Python to C++

The Python version (until December 2026) and this one got the same 1656 pictures from five synthetic videos. Every frame had
the same flags and the same reason, and the heights differed by less than 1e-11 mm. One of these runs is kept in
`fixtures/python_reference.csv`; the test "estimator gives the Python version's numbers" repeats it for the estimator.

Changed on purpose: ack reasons are the contract's (`out_of_range` instead of a sentence); without any calibration the
marks are looked for every second instead of every minute; the live window is OpenCV's.

## Requirements

| Req | Level | State |
|---|---|---|
| R2.1 60 fps, camera delay | B | frame rate **pass**: 60.02 fps over 300 s, fewest in one second 59; camera delay **not run** (`m2 bench delay` is ready, tested with a simulated camera), 30 ms is assumed |
| R2.2 newest frame, < 10 ms | S | pass, 0.11 ms |
| R2.3 rod, 10 mm | B | **not run** (camera): `m2 bench rod` |
| R2.4 moving ball < 5 mm RMS | S | pass, wave 1.4 mm, step 0.5 mm |
| R2.5 filtered < half the raw spread | S | pass, 0.19 |
| R2.6 glare, LED display, weak and strong light | S | pass, at most 0.2 % invalid, none wrong |
| R2.7 impossible readings | S | pass, 400 of 400 refused |
| R2.8 gaps | S | pass, bridged within 9.7 mm, invalid after 85 ms |
| R2.9 moved camera, no ball, low fps | S | pass |
| R2.10 delay compensated | S | pass, 0.25 ms |
| R2.11 live settings, ack | S | pass, 15 ms |
| R2.12 failures, restart | S | pass, 0.3 s |
| R2.13 runs alone | S | pass on Ubuntu 24.04; the camera opens with its profile; Windows not run |
| Hand mode (new) | S | pass on synthetic hands, error at most 2 mm; **not run** with a real hand |

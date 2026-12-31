# M4 — Motion Planning, Plant Model and Digital Twin

**Team:** Adem Erkiletlioğlu, Umutcan Çetin, Mustafa Yıldız, Mert Sefa Yavuz

**Stack:** C++17 (the web twin has a short script around it). Library: raylib (the twin's window; CMake downloads it)

M4 decides where the ball goes and models how it moves.

| Part | What it does |
|---|---|
| Trajectory program | turns the mode and settings into target heights (hold, sine, asymmetric wave), refuses settings the ball cannot follow, adds feed-forward, sends `target_points` 30 times a second, 200 ms ahead |
| Model fit | fits the plant model to the characterization dataset, writes the model file |
| Model program | predicts the ball's height from the throttle the motor gets (the ghost ball) |
| Digital twin | shows the rig, the ball and the ghost ball in 3D: a desktop program for recordings and live data, and a small version for a web page |

## Build and test

Needs CMake 3.25+ and a C++17 compiler (gcc, clang or MinGW-w64). On Linux the twin also needs
`sudo apt install libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev` (without them
everything but the twin is built). In this folder:

```
cmake --workflow --preset default         configures, builds and runs the tests
```

M4 builds on its own: it needs no other module, only the message names and ranges in
`shared/contract/schemas/contract.json`.

The tests take about a minute (the target stream and the ghost ball run in real time) and write
`reports/test_report.md` with the measured value of every requirement.

- `M4_LONG=1` uses the durations of the documentation (10 minutes of targets).
- `M4_RIG_DATASET=FILE` also checks R4.6 on another dataset of the rig (`m4 rig-log`).
- R4.11 opens the twin's window for 10 s; on a computer without a screen it is reported as UNDECIDED.

## Run

The programs are `m4` and `m4_twin` in `build/`; `m4 help` lists every option.

```
m4 demo-data                              synthetic dataset -> model fit -> synthetic session (data/)
m4 trajectory                             the trajectory program (Ctrl+C stops it)
m4 model                                  the model program, the ghost ball
m4 board LOG --port /dev/ttyUSB0          the rig's control board over USB (see below)
m4 rig-log LOG...                         flight logs of the rig -> data/rig_dataset.csv
m4 fit --dataset FILE                     fits the model to a dataset
m4 scenario demo/1_waves.toml --watch     flies a scenario file, again after every save
m4 send frequency 0.2                     plays the gateway: one command, prints the answer
m4 receive                                plays the control board: prints the targets it gets
```

How to write scenarios: [demo/COMMANDS.md](demo/COMMANDS.md).

### On the rig

The control board of the rig has no Wi-Fi. `m4 board` takes its place in the network over the USB cable:
it follows the log of what the board prints, sends the contract's `status` for it, and types M4's targets
and the dashboard's Stop for it. One command on the laptop at the rig starts all of it, M2 and M5
included:

```
scripts/rig/install_rig.sh        once: builds everything, puts two icons on the desktop
scripts/rig/start_rig.sh panel    camera, recording, gateway, M4; opens the dashboard
```

- **The motor starts only with the button at the rig.** The dashboard's Start and Reset are refused; Stop
  works, and it is confirmed only when the board has said that the motor is off.
- Hold, sine and asymmetric wave work from the dashboard and the phone app. The board takes whole
  centimetres between 15 and 80; it gets the height of 200 ms ahead, which makes up for a part of the
  way through the cable and the ball's own delay. M4's feed-forward does not reach the board this way.
- When somebody at the rig turns to the knob or starts one of the board's own tests, no targets go out until
  the board is told `mod el` (`panel` in the window of `start_rig.sh`).
- Stop keeps the chosen shape: after a wave the next flight goes on with it. Choose Hold first when the ball
  should stand still.
- The game is not available: the rig's firmware has none.

### The rig's model

`config/rig_model.json` is the model of the real rig: the trajectory program plans with it and the model
program flies the ghost ball with it. It was fitted to the flights of 30 December 2026
(`reports/archive`) and predicts flights it has not seen 21 mm RMS off over 2 s, where R4.6 allows
50 mm: [the numbers and a picture](reports/archive/2026-12-31_rig_model/README.md).

After a change of the rig (motor, cap, tube, ball) fit a new one. `scripts/rig/start_rig.sh` saves every
flight in `~/ucuslar`:

```
m4 rig-log ~/ucuslar/*.log
m4 fit --dataset data/rig_dataset.csv --out config/rig_model.json
```

`m4 rig-log` leaves out flights without the cap on the tube, flights in which M1 was silent for a while
and flights that a fault stopped, and prints the reason for each. The logs must include a fast sine
(`sinir 30 50` on the board): it uses the whole throttle, and only that shows how strongly the throttle
acts on the air (`throttle_gain`) and what a moving ball loses (`moving_loss_at_1_m_s`). Without one the
fit takes the air as proportional to the throttle, which is good enough for slow flights only.

M3's simulator reads only `hover_rpm`, `terminal_velocity_mm_s` and `tau_bottom_s` of a model file. Give
it the file of the synthetic rig (`m4 demo-data` writes `data/model_parameters.json`): with the rig's
numbers alone its ball would answer too strongly.

### Twin

```
m4_twin                                   the last flight of m4 scenario
m4_twin FILE                              a session file (or drop one on the window)
m4_twin --live ws://HOST:PORT/PATH        live data from a gateway
```

A file is opened again when it changes, so `m4 scenario FILE --watch` in one terminal and `m4_twin`
next to it show every saved scenario at once.

The rig stands in a photographer's studio. Behind the ball hangs its flight of the last seconds, as a
camera with a flashing lamp would take it: a picture of the ball every 250 ms, the target's way in orange
and the model's in blue, all at their real heights. The streaks in the tube rise at the air speed that
the model gives for the blowers' speed.

In hand mode (M2) the twin also shows the hand: palm down beside the tube, its fingers at the height
that M2 measured, with a dotted line to the tube and its way in violet behind the ball. When M2 loses
the hand, it fades where it was seen last, and M2's reason stands in its place ("no hand", "too thick:
hold the hand flat, palm down"). For this the twin needs only M2 and the gateway: it also shows the
ball and the hand while M3 and M4 are not in the network. On the rig it runs beside the dashboard:
`m4_twin --live ws://127.0.0.1:8080/ws`.

The line below is the whole flight, with a tick for every command (red: refused). Heights that come one
after another, from the hand or from the phone, are one line instead of many ticks. Click or drag there to
go to a moment, and point at a tick to read what became of the command. Drag the picture to turn it,
drag it with the middle button held to move it, use the wheel to zoom, Space to pause, the arrow keys to
jump 2 s, V for the whole rig, R to put the picture back as it was. The twin only watches: it has no
code that sends a command.

### Twin for a web page

The same twin, also in C++, compiled to WebAssembly for a box of a page. M5's dashboard shows it:
`cmake --build build --target studio` in the repository's root folder builds both and puts them together.
On its own (needs clang, as M5's dashboard does):

```
cmake --build --preset default --target m4_twin_web
build/web/twin/twin.js      a small script: messages in, picture out
build/web/twin/twin.wasm    the twin
build/web/twin/*.otf        its font (Helvetica)
```

It shows the hand as well, without its shadow on the board. Any other page can use the folder like this:

```js
const { mount } = await import("./twin/twin.js");
mount(element, { subscribe: (listener) => { /* call listener(frame) for every parsed frame of /ws */ } });
```

## Phone app

`m4_app` steers the ball from a phone. It shows the same rig as the twin, with a slider beside the tube:
the handle stands as high as the ball it moves.

- **Steer from this phone** takes control from the gateway. The ball stays where it is (a wave ends), and
  the slider's line lights up. Drag the handle and the ball follows it: the app sends every new
  height while the finger moves, up to 60 a second. While the centre is still moving, M4 takes a
  shorter step (`follow_step_min_s`), so the target stays a few tenths of a second behind the finger.
- Without the switch the dashboard steers, and the handle follows its target by itself.
- **Stop**, **Start** and **Reset** also work without the switch, unless the dashboard holds control: then
  the gateway refuses them and the app says so. Stop is not an emergency stop, it needs the Wi-Fi.
- When the phone sleeps or loses the Wi-Fi, the gateway takes the control back: measured 7 s with the
  Python gateway and 14 s with the C one.

For the gateway the app is one more browser (contract, section 5), so it needs no change there. On a
computer it opens in a window the size of a phone:

```
m4_app                                    asks for the gateway's address and remembers it
m4_app --gateway 127.0.0.1                port 8080
m4_app --gateway 127.0.0.1:9000
```

For a phone (Android 8 or newer, 64 bit) it is packed without Gradle or Java code. Needs the Android SDK
with build-tools and a platform, the NDK (r25 or newer), a JDK and Ninja; `ANDROID_HOME` and
`ANDROID_NDK_HOME` say where they are:

```
cmake --preset default
cmake --build --preset default --target m4_contract
cmake --preset android
cmake --build --preset android            build/android/m4_app.apk
adb install -r build/android/m4_app.apk
```

Without all that: the workflow "M4 motion, model and twin" on GitHub builds the APK too (artifact
`m4-app-apk`).

## Code

Read the files in this order; each header starts with what the part does. `.clang-format` holds the code
style; its first line is the command that applies it.

| File | What is in it |
|---|---|
| `src/model` | the plant model: blowers, air, ball |
| `src/trajectory` | target heights, joining changes without a jump, feasibility check, feed-forward |
| `src/ghost` | the ghost ball: the model's prediction with a slow correction towards the measured height |
| `src/fitting` | dataset file and the least-squares fit |
| `src/rig_log` | reads the flight logs of the rig |
| `src/programs`, `src/net` | the two programs that run during a session, sockets |
| `src/board` | the rig's control board over USB: its text becomes `status`, M4's targets become its text |
| `standins/simulation` | stand-in rig, zone game, hand tracking, synthetic dataset, scenario files |
| `src/messages`, `src/config`, `src/common.hpp` | JSON messages, TOML and model files, small tools |
| `src/main` | the `m4` command |
| `contract/` | the contract's C library (JSON, checks of messages and files), copied from M5 |
| `twin/rig` | what the twin shows: parts of the rig, messages over time, texts |
| `twin/shapes.hpp`, `twin/shading.hpp` | the rig as triangles, and how glass, steel and wood are lit; both twins use them |
| `twin/hand.hpp` | the hand of the hand tracking, made from bones at the start of the twin |
| `twin/panel`, `twin/colours.hpp` | the texts, the line of time and the buttons of the window |
| `twin/text` | letters on the picture, for the window and the phone app |
| `twin/scene`, `twin/bake.hpp` | the 3D picture of the window; the soft light, worked out once at the start |
| `twin/twin` | the twin's window: files, live data, camera |
| `app/remote` | the phone app's side of the control rules, without network and drawing |
| `app/app` | the phone app: slider, switch, buttons, the gateway's address |
| `app/android` | the Android build: `android.cmake`, `pack.cmake` (the APK), the manifest |
| `twin/fonts` | Helvetica as TeX Gyre Heros, unchanged; GUST Font License |
| `twin/web` | the twin for a web page: `twin_wasm.cpp`, its script `twin.js`, and `write_parts.cpp`, which hands it the rig's parts during the build |

`config/m4.toml` holds every address, port, rate and limit; `config/dimension_sheet.json` every size the
twin draws (design values until the rig is measured; the rods and rings that hold the tube are a
suggestion).

## Messages

As in the shared contract, version 1.2.0 (`shared/contract/protocol.md`): JSON over UDP, one message per
datagram.

| Direction | Message | From / to | Rate |
|---|---|---|---|
| in | `command`: `mode` (hold, sine, asym) or `set` of one of M4's seven parameters | M5 | on change |
| in | `status`: state, mode, height used, blower speeds and power | M3 | 30 Hz, over USB 10 Hz |
| out | `target_points`: targets up to 200 ms ahead, `ff` (extra rpm above hover), `top` (assist level) | M3, copy to M5 | 30 Hz |
| out | `ack`: `ok`, the value in force, the contract's reason; M4 adds `detail`, the reason as a sentence | M5 | per command |
| out | `model_height`: the ghost ball's height | M5 | 30 Hz |
| out | `status` and `ack` in the name of the rig's board (`m4 board`) | M5, M4 | 10 Hz, per command |

In hand mode M2 adds `hand_mm`, `hand_valid` and `hand_reason` to its `height` message. They are not in
the contract, which lets a sender add fields; the twin reads them when they are there, and a hand that
cannot be read never costs the ball's height. M2 sends the targets of the hand to M4 as `mode hold` and
`centre_mm`, so for the trajectory program they are commands like all others.

Inside M4 the settings have their own names (`frequency` is `freq_hz`); `src/messages.cpp` is the only
place that translates. A command is checked against the contract's range first, then against what the
ball can follow (`infeasible`). The session log, the dataset and the model file are the contract's too; a
test runs the contract's validators over everything M4 writes.

On the rig a wave must not be faster than M3 moves its target: 300 mm/s with the cap on the tube
(`wave_speed_max_mm_s`; without the cap M3 manages 100 mm/s). The heights stay between 150 and 800 mm.
Both limits are in `config/m4.toml`, and a refusal names the highest frequency that the asked shape can be
flown at: 0.31 Hz for a sine of 150 mm. The demo scenarios fly a simulated rig without these two limits.

The board gets its address from the network, so `control_board_host = "auto"` in `config/m4.toml`
sends the targets to the address its `status` comes from (the board sends it to M4's ports). Until the
first one arrives no targets go to the board; `m4 receive` sends a status of its own for that. A fixed
address works too.

## Requirements

| ID | Requirement | Test |
|---|---|---|
| R4.1 – R4.12 | targets, changes, refusals, stream, fit, prediction, feed-forward, missing file, ghost ball, twin | `tests/test_m4.cpp` |
| R4.13 | runs alone on Windows and Linux | CI |
| Board over USB (no ID yet) | the board's text becomes `status`; targets and Stop reach it, and only its own word confirms them | `tests/test_m4.cpp` |
| Hand (no ID yet) | the ball follows the simulated hand; the twin shows the hand at the measured height | `tests/test_m4.cpp` |

R4.6 is measured on the real rig's flights of 30 December 2026: every third run is kept back from the
fit and predicted.

## Compared with the Python version

`fixtures/python_reference.jsonl` holds what the Python code answered to about 1000 random commands; the
first test checks that the C++ code gives the same answers, reasons and targets. Measured on the same
computer (2 cores, best of several runs, Python 3.13 and gcc 13):

| | Python | C++ | Faster |
|---|---|---|---|
| one `target_points` message (11 targets) | 88 µs | 2.5 µs | 35x |
| checking one command | 48 µs | 0.7 µs | 70x |
| one `status` in, ghost ball out | 15 µs | 1.3 µs | 12x |
| model fit, 24 runs | 3.8 s | 10 ms | 380x |
| reading the dataset | 14 ms | 1.7 ms | 8x |
| a 120 s scenario flight | 238 ms | 12 ms | 20x |

Part of the fit's gain is the method: one round of derivatives replays the runs 5 times instead of 23
(one start velocity per run no longer needs a replay of all the others).

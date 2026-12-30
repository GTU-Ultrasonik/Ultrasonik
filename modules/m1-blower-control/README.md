# M1 — Blower Speed Control and Safety

**Team:** Efe Kaya, Ümit Gül, Ömer Faruk Gedikli, Hamdi Enes Taşınma

**Stack:** C (hardware-free core) and C++ (ESP32 glue, computer-side tools). CMake builds everything that runs on a
computer, PlatformIO the ESP32 firmware.

**Status:** all S-level requirements (R1.1, R1.4, R1.6–R1.11, R1.13) pass against the simulated blower. The
`esp32_simblower` firmware ran on a DevKit on 3 December 2026 (`reports/2026-12-03_board_dataset`, measured with the
earlier Python tools). The C++ tools give the same dataset as the Python ones on the virtual board, value for value;
**they have not been run against a real ESP32 yet**, only over a pseudo serial port. The Python tools
(`tools/*.py`, `tests/run_all.py`, `tests/python/`) stay until that is done and are not developed further.
**Not run:** the B tests R1.2, R1.3, R1.5, R1.4(d), R1.8(e) (driver board, blowers, pulse generator, oscilloscope) and
the rig test R1.12. Design notes and open points: [HANDOFF.md](HANDOFF.md).

## Interface
- Inputs: `fan_cmd` (M3, serial 100 Hz), `fan_config` (M3, on change), bottom speed pulses, E-stop state.
- Outputs: `fan_state` (M3, 100 Hz), PWM and enable for both blowers, heartbeat to the hardware watchdog,
  characterization dataset (CSV + plots).
- Shared protocol: [shared/contract](../../shared/contract/) is still a draft (issue #1). **The payload layouts
  in `src/core/contract/m1_contract.h` are provisional and the same as M3's** (`fan_cmd` 4 bytes, `fan_config`
  8 bytes, `fan_state` 12 bytes); the native contract test checks M3's golden `fan_cmd` / `fan_state` frames
  byte for byte. Two M1-local additions that M3 never sends: the `BENCH` flag (0x04) in `fan_cmd` (direct power,
  for the characterization tool) and the `SIM_CTRL` frame (0x7F, simulated-blower firmware only).

| fan_state field | Type | Meaning |
|---|---|---|
| bottom_rpm | uint16 | measured bottom speed |
| bottom_power_pm, top_power_pm | uint16 | applied power, per mille |
| state | uint8 | 0 off · 1 armed · 2 run · 3 fault · 4 E-stop |
| fault_code | uint8 | contract 1.2.0: 0 none · 1 link lost · 2 no speed at start · 3 speed lost · 4 E-stop · 5 power-up (until the first re-arm) · 6 self-check · 7 new M3 session |
| echo_seq | uint32 | sequence number of the last accepted `fan_cmd` |

## How it works

```
fan_cmd ──> frame check ──> fixed limits ──> state machine ──> bottom: PI + feed-forward ──> power rate limit ──> PWM
(M3)        CRC, seq,        rpm ≤ 6000,       off/armed/run/     (one update per speed       4000 ‰/s, ≤ 90 %
            session,         level ≤ 3         fault/E-stop       reading; open loop when      (fan_config can only
            98 ms timeout                      latched, re-arm    pulses are overdue)           lower the limit)
                                                                  top: fixed duty per level ──────────────────────> PWM
speed pulses ──> period of the last two pulses ──> faults: no pulse 500 ms after switching on, 300 ms lost while running
E-stop pin ──> state E-stop at once          heartbeat: toggles every 5 ms only while new valid fan_cmd arrive
                                             fan_state: every 10 ms to M3
```

Everything above is in `src/core/m1_core` (no hardware calls, time passed in) and is tested natively against
a simulated blower; `src/firmware/main.cpp` only moves bytes, pulse times and pin levels.

## Layout
| Path | Contents |
|---|---|
| `platformio.ini` | Builds: `native` (tests), `esp32` (blower controller), `esp32_simblower` (same firmware, simulated blower inside, M3 link on USB) |
| `src/core/m1_core/` | `m1_ctrl` (states, link, limits, faults, heartbeat, fan_state), `m1_pi` (PI + feed-forward curve), `m1_speed`, `m1_blower_sim`, `m1_limits.h` (fixed limits) |
| `src/core/contract/` | Serial frame codec (CRC-16/CCITT-FALSE, sessions, sequence numbers); payloads provisional, same as M3 |
| `src/core/m1_bench/` | Simulation bench: the core against the simulated blower with a stand-in M3 (tests and virtual board only) |
| `src/firmware/` | ESP32 glue: `main.cpp` (1 kHz control task on core 1, tach ISR), `m1_pins.h` (provisional wiring) |
| `CMakeLists.txt` | The program `m1`, the native tests and the tool tests |
| `tests/native/` | Unity tests, one folder per requirement; names carry the ID (`test_R1_4a_...`) |
| `tests/tools/` | The tools against the virtual board and over a serial link (R1.11, R1.13) |
| `standins/` | `sim_ball.hpp` (simulated ball, plays M2), `fake_board.hpp` (virtual board behind a pseudo serial port), `vboard/` (virtual board of the Python tools) |
| `tools/` | The program `m1`: `characterize` + `dataset` (R1.11), `demo`, `manual`, `report` (R1.13), `link` (virtual and serial board, stand-in M3), `serial`, `plot` (SVG), `live` + `window` (raylib) |
| `config/` | `m1_config.example.json` (ports; the limits are in the firmware, never in a config file) |
| `reports/` | Curated reports; `reports/generated/` is local output and not committed |

## Build and test (Windows, Linux, macOS)
Needs CMake 3.25+ and a C++17 compiler (gcc, clang, MinGW-w64 or Visual Studio). On Linux the live window also needs
`sudo apt install libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev` (without them everything but
the window is built); on macOS `xcode-select --install` and `brew install cmake`. In this folder:

```
cmake --workflow --preset default      configures, builds, runs all tests and writes the report
```

The program is `build/m1` (Visual Studio: `build\Release\m1`); `m1 help` lists every option. The report goes to
`reports/generated/report_<system>_<time>.md`: commit and environment, every requirement with its tests and result, the
measured values against their limits, the demo timeline and the dataset plots. `m1 report --firmware` also builds the
ESP32 firmware. CI: `.github/workflows/m1-blower-control.yml` runs the same command and the firmware build on
`ubuntu-latest` and `windows-latest`.

The ESP32 firmware needs PlatformIO (`python -m pip install platformio==6.2.0`; it is itself a Python program):
`pio run -e esp32 -e esp32_simblower`. `pio test -e native` runs the native tests without CMake.

### Characterization tool (R1.11)
```
m1 characterize                          virtual board: blower plan, 3 repetitions, < 1 s
m1 characterize --port COM7              real board (or the esp32_simblower build), real time, about 11 minutes
m1 characterize --port COM7 --heights 5011 --plan ball --out <blower dataset folder>
                                         on the rig with M2's heights: ball tests, added to it
m1 characterize --validate reports/generated/dataset_<time>
```
Ports: `COM7` (Windows), `/dev/ttyUSB0` (Linux), `/dev/cu.usbserial-0001` (macOS). The plan stops with an error when
the controller switches off during a test (fault, E-stop, lost link).

`--plan blower` (default) needs no ball. `--plan ball` needs the ball, M2's heights and the folder of a blower
run; it adds its runs to that folder. `--plan all` runs both in one go.
`--no-top` leaves out the tests of the top blower, for a rig without one (`top_levels`, `top_assist`).

**Main output: `dataset.csv`** in the format of contract 1.2.0 (`shared/contract/protocol.md`), the file M4 fits
its model from. One row per 10 ms sample, one test per run. Test names match the names M4 uses:

| Plan | Test | What it shows |
|---|---|---|
| blower | `speed_curve` | speed at each direct power (bench mode, `direct_pwm_pm` set, `cmd_rpm` empty) |
| blower | `speed_sweep` | 8 wanted speeds, 1.5 s each: M4's speed limits |
| blower | `spin_up` | start from rest at 30/60/100 % |
| blower | `speed_step` | wanted-speed steps: M4's bottom-blower lag |
| blower | `top_levels` | the top blower's levels |
| ball | `hover` | the speed that holds the ball at 250/500/750 mm; recorded from lift-off (a ball on the grille does not follow M4's model) |
| ball | `ball_step` | the ball moved ±100 mm around 500 mm by small speed steps: M4's hover speed and terminal velocity |
| ball | `top_assist` | the top blower switched on under a near-hover bottom speed: M4's top-blower terms |

The summary files (`speed_curve.csv`, `spinup.csv`, `steps.csv` + `step_traces.csv`, `top_levels.csv`,
`hover.csv`), `meta.json` and the plots stay as before, for the report. The validator checks `dataset.csv`
against the contract's rules and the summaries with the M1 checks. Datasets from before 7 December
(`m1-dataset/0.1`, without `dataset.csv`) do not pass it.

### Demo and manual control
```
m1 demo                                  virtual board, live window, in real time
pio run -e esp32_simblower -t upload     firmware with the simulated blower on the board, then:
m1 demo --port COM7                      the same scenes against the board (USB serial)
m1 manual --port COM7                    play M3 by hand: speed 3000, limit 50, cut, estop, ... ('help' lists them)
```
Scenes of the demo: power-up (off), re-arm, speed steps 30 → 70 → 50 → 30 %, link loss, commands again (still off),
absurd limits, speed signal cut (fault), E-stop; each prints the expected and the reported state. `--no-plot` uses the
console only; `m1 manual --save plot.svg` saves the last 20 s.

### Real board
`pio run -e esp32 -t upload` (M3 link on UART2). Two builds need only the USB cable:
`esp32_bench` takes text commands in `pio device monitor` (`rpm 3000`, `on`, `off`, `power 60`, `status`), and
`esp32_usb` puts the M3 link on USB for `m1 characterize --port ... --no-top` (about 11 minutes) and `m1 manual`.
Without an E-stop, connect GPIO35 to GND, otherwise the board reports a pressed E-stop.
The settings of the real blower (speed curve, kp 0.1, ki 0.2, 3 s start-up time) are in
`src/core/m1_core/m1_real_blower.c/.h`; the simulated blower keeps its own. Wiring in `src/firmware/m1_pins.h` (provisional): M3 link on UART2 GPIO16/17,
PWM 25 kHz on GPIO25 (bottom) / 26 (top), enables GPIO27 / 14, speed signal GPIO34 (pull-up on the driver board). The bottom PWM is inverted (BC337),
E-stop state GPIO35, heartbeat GPIO32. The USB serial prints one status line per second.

### Brushless motor
The PC blower answered a command only after about 0.5 s, and the ball wandered (mean error 7.6 cm). The rig now uses a
T-Motor AT2312 KV1150 with a Skywalker ESC at 12 V. `pio run -e esp32_esc -t upload` builds M1 for it:

- ESC signal on **GPIO18**, ESC ground to M1 ground; the ESC's 5 V wire stays open. GPIO35 to GND as before (E-stop).
- **`bottom_rpm` carries a throttle, not a speed:** pulse = 1000 us + value / 20, at most 1270 us (the 90 % limit).
  `fan_state.bottom_rpm` is the applied throttle in the same units. The motor has no speed signal, so the speed faults
  are off in this build; link loss, re-arm, limits and E-stop work as before (`test_esc`).
- The ESC reads its pulse in steps of about 3 us, too coarse for the ball. M1 moves the pulse between neighbouring steps
  (`m1_dither.h`). `top_level` 3 switches that off; this rig has no top blower.
- The pulse width is written once per pulse, in the last 2 ms before the pulse starts. Do not call `ledcWrite()` more
  often: Arduino core 4.0.0 waits up to one PWM period (20 ms) in it (the core pinned in `platformio.ini` does not). On the
  board flown until 30 December, built with the Arduino IDE, that had slowed the 1 kHz control task: 25 `fan_state`/s, and
  flights stopped with "M1'den ses kesildi". M3 prints the rate (`M1 saniyede N mesaj`): 100 is right.
- Calibrate the throttle range of a new ESC (1000..2000 us) once, with the propeller off.

## Requirement traceability
| Req | Level | Tests | Issue | State |
|---|---|---|---|---|
| R1.1 speed step ≤ 500 ms, overshoot < 15 % | S | `test_step` | #2 | pass (210 ms, 2.1 %; ±20 % model error: ≤ 375 ms, ≤ 8 %) |
| R1.2 real blower holds speed | B | `m1 characterize --port` | #33 | not run (open-loop S part passes: 0.1 % on the nominal curve) |
| R1.3 speed within 2 %, 0 rpm in 200 ms | B | pulse generator | #33 | not run (computation passes natively) |
| R1.4 outputs off ≤ 100 ms without valid commands | S (+B d) | `test_link` | #3 | pass (98 ms; repeated frame; new session) |
| R1.5 hardware watchdog | B | driver board | #4 | not run (heartbeat stops ≤ 95 ms natively) |
| R1.6 limits | S | `test_limits` | #3 | pass (≤ 900 ‰, rate limit kept, 60 s fuzz) |
| R1.7 corrupted frames | S | `test_frames` | #3 | pass (6000+ corrupted in 10 min, 0 acted on) |
| R1.8 faults, latched, safe start | S (+B e) | `test_faults` | #2 | pass (500 ms / 294 ms; no power rise on a cut wire) |
| R1.9 E-stop ≤ 20 ms | S | `test_estop` | #5 | pass (10 ms) |
| R1.10 fan_state 100 Hz, top level | S | `test_state` | #5 | pass (no gap > 21.3 ms with a jittering loop) |
| R1.11 tool, valid dataset | S | `test_tools` | #6 | pass (virtual board) |
| R1.12 rig dataset | R | `m1 characterize --port --heights` | #35 | not run (rig) |
| R1.13 Windows and Linux | S | `test_tools`, `m1 report`, CI | #7 | pass on Linux; Windows builds, its tests run in CI |

Values from the development run; the report of each run is the evidence.

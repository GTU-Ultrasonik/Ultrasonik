# M3 — Control Firmware

**Team:** Rüya Koçak, Yusuf Batuhan Işık, Adem Erkiletlioğlu, Umutcan Çetin

**Stack:** C (hardware-free core, HIL simulator, reports, live panel) and C++ (ESP32 glue). CMake builds everything that runs on a computer, PlatformIO the ESP32 firmware. No Python in this module.

**Status (2026-12-22):** the computer-side tools are now in C; the virtual-board suites pass on Windows and Linux. The C tools have not been run against the real ESP32 yet: repeat the board HIL with `m3_verify board`. The results below are from the earlier Python tools.

**Status (2026-12-01):** The local Windows working tree based on `9f0082e` passed 112 native C tests, 25 Python tests, 24 Verification Center tests, 110 virtual safety scenarios and 10 virtual performance scenarios. Both firmware build targets (`esp32`, `esp32_simball`) compiled. These are local software results (281 test/scenario executions, excluding builds), not clean-commit or physical-board verification. See [requirement traceability](REQUIREMENTS_TRACEABILITY.md) for evidence paths and limitations. The current clean-checkout Windows/Linux CI results are pending. Prior Windows V0.3 evidence is available in [the historical report](reports/2026-11-30_virtual_windows/). The earlier ESP32 HIL report ([2026-11-28](reports/2026-11-28_board/)) predates the communication changes; it recorded 2.08 ms worst height-to-command latency, zero lost heights, and a 100.1 ms fan-state loss response (above the strict 100 ms limit). **Board HIL 2026-12-02** ([report](reports/2026-12-02_board/)): `main` at `fbbca48` plus the decoder fix and the game scenario, on the real ESP32 with both adapters: every scenario passes, R3.3 worst 2.18 ms over 10 min with Wi-Fi load (0 above 5 ms, 0 lost), fan-state loss 96.5 ms, game link 30 Hz. Rig tests (B, R) remain unverified.

## Interface
- Inputs: height (serial, M2), fan_state (serial, M1), target_points (UDP, M4), game_out (serial, game board), command (UDP, M5).
- Outputs: fan_cmd (serial, M1), status and ack (UDP, M5/M4). fan_config (serial, M1; transmission infrastructure, policy pending), game_in (serial, game board).
- Shared protocol: [shared/contract](../../shared/contract/) is still a draft (issue #1). **The frame
  payload layouts (`src/core/contract/`) and the JSON field names (`src/core/m3_core/m3_net.h`) used here
  are provisional and local to M3.** They follow the documented content of each message and will be
  replaced by the frozen shared contract. No shared file is changed by this module.

## Layout
| Path | Contents |
|---|---|
| `platformio.ini` | Builds: `native` (tests), `esp32` (control board), `esp32_simball` (same firmware with a simulated ball inside) |
| `src/core/m3_core/` | Hardware-free control logic: PID, state machine, height gate, target buffer, command checks, stuck-ball warning, network messages, plant model |
| `src/core/contract/` | Serial frame codec (CRC16/CCITT-FALSE, sessions, sequence numbers); payload layouts provisional |
| `src/firmware/` | ESP32 glue: control task on core 1; rx and Wi-Fi/UDP tasks on core 0; `m3_config.h` |
| `tests/native/` | Unity tests, one folder per suite; names carry the requirement ID (`test_R3_5_...`) |
| `tests/host/` | Tests of the computer-side tools: a person's actions, M5 alone, raw frames, M2 stand-in, options |
| `standins/hil/` | HIL simulator playing M1, M2, M4, the M5 operator and the game board: `m3_hil` (one run), `m3_verify` (suites and reports), `m3_panel` (live window), `m3_console` (UDP console) |
| `standins/common/` | Serial port, UDP, clock and threads for Windows and Linux |
| `standins/vboard/` | Virtual board: the same `src/core` code, linked into the HIL tools; `m3_fake_board` puts it behind pseudo serial ports (Linux) |
| `standins/m2/` | M2 stand-in filter for the tests (weaker than M2's own R2.4/R2.5 limits) |
| `standins/tuning/` | Gain search over R3.9 and T3.8 |
| `fixtures/` | Contract test vectors |
| `config/` | `hil_config.example.json` (copy to `hil_config.json` for your ports; that copy is not committed) |
| `reports/` | Curated reports and plots; `reports/generated/` is local output and not committed |

`src/core` never calls hardware; time is always passed in. PlatformIO's folders are renamed in
`platformio.ini` because the repository `.gitignore` ignores every `lib/` folder.

## Run and test (Windows and Linux)
Requirements: CMake 3.25+ and a C compiler (Visual Studio, gcc or clang). The first configure downloads
Unity (tests) and raylib (panel). On Linux the panel also needs
`libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev`; without them it is left out.
From this folder:

```
cmake --workflow --preset default
```

This one command builds the core, the tools and the tests, and runs: the unit tests, every HIL scenario,
110 failure runs and the performance suite, all on the virtual board. The reports are in
`build/reports/verify_<suite>_<time>/report.md`: commit, every requirement with its checks and result, the
measurements, and a folder per run with JSON, CSV traces and SVG plots (open them in a browser). The
programs are in `build/`, with Visual Studio in `build/Release/`.

The ESP32 firmware is built with PlatformIO: `pio run -e esp32 -e esp32_simball`. (PlatformIO is itself a
Python program; nothing in this module is.) `m3_verify software --firmware` adds that build to the report.
CI: `.github/workflows/m3-control-firmware.yml` runs both on Linux and Windows.

### One run: m3_hil
```
build/Release/m3_hil --scenario step --seed 13
build/Release/m3_hil --scenario hold --noise-mm 5 --drop 0.05 --duration 35
build/Release/m3_hil --scenario hold --plant-params ../m4-motion-model-twin/data/model_parameters.json
build/Release/m3_hil --help
```
`--plant-params` flies the ball of M4's model file (`hover_rpm`, `terminal_velocity_mm_s`, `tau_bottom_s`,
written by `m4 fit`); a file it cannot use is refused. Without it the ball is the textbook one the gains
were tuned on (6 m/s of air at hover). The ball inside `esp32_simball` is M4's demo model (1.7 m/s), so
M4's feed-forward fits it. Neither was measured on the rig: with a real ball that needs faster air than
M4's model says, M4's feed-forward is too large, so fit the model to M1's data first.

It prints each check (PASS/FAIL) and the result as JSON, writes JSON, CSV and SVG to `--output-dir`
(`reports/generated`), and exits 0 only if every check passed.

Scenarios: `hold`; `step` (M4 stand-in holds 500 mm, moves to 300 mm, then the measured 30 → 50 cm step; T3.8);
`targets` (M4 wave, clock offset, random network delay up to 150 ms; T3.7); `commands` (live changes
and refusals while flying; T3.10); `game` (a script plays the game board); failures `camera_loss`,
`bridged_only`, `m1_fault`, `estop`, `fan_state_lost`, `repeated_frame`, `m2_restart` (failure at 10 s,
cause cleared at 11 s, Reset/Start at 12 s; T3.2, T3.5, T3.6, T3.11). They send JSON Reset and Start
commands, as M5 would.

### Suites: m3_verify
```
build/Release/m3_verify safety                               # 110 failure runs
build/Release/m3_verify performance                          # hold, step, robustness, 600 s of fan_cmd timing
build/Release/m3_verify software --tests build/Release       # unit tests and every scenario, by requirement
```

### Live panel (demo): m3_panel
```
build/Release/m3_panel                       # choose the board in the window
build/Release/m3_panel --scenario step       # watch an automatic scenario at normal speed
```
Live plots on the left; on the right a panel that **stands in for the M5 operator and M4** (it is not
the M5 dashboard): Reset / Start / Stop and hold / wave / game as JSON commands; the height as M4's
`target_points` (slider, or Up/Down ±50 mm) and a wave; failure switches for the simulated camera and M1;
one parameter at a time with the board's answer; the board's status. Keys: Up/Down height, S Stop,
G Start. Closing the window ends the run and saves its files.

With `--no-m4` it sends no targets, so M5's gateway can set the height (`set target_mm`). M5's gateway
listens on UDP 5010 too: on the same computer add `--listen 5006`.

### HIL with the real board
Wiring (all 3.3 V, common ground; on many DevKit boards the pins are printed D16, D17):
- board USB → computer (directly, no hub): height link and flashing
- USB–UART adapter TXD → GPIO16 (RX2), RXD → GPIO17 (TX2), GND → GND: M1 link (fan_cmd / fan_state)
- second adapter TXD → GPIO26 (RX1), RXD → GPIO27 (TX1), GND → GND: game-board link (game_out / game_in);
  the `game` scenario plays the game board on it (Section 6.6). Without it, run with `--no-game`.

Do not connect the adapters' 3.3 V/5 V pins; the board is powered from its USB.

1. Wi-Fi (2.4 GHz only): create `src/firmware/wifi_secrets.h` (not committed) with
   `#define M3_WIFI_SSID "name"` and `#define M3_WIFI_PASS "password"` (quotes required).
   The computer must be on the same network, with the network profile set to Private and inbound
   UDP 5010 allowed for the tools (`m3_hil`, `m3_verify`, `m3_panel`, `m3_console`) in the firewall.
2. Copy `config/hil_config.example.json` to `config/hil_config.json` and set `height_port` (board)
   and `m1_port` (adapter), `game_port` (second adapter). `board_ip: auto` takes the address from
   the board's status.
3. First check, simulated ball inside the board:
   ```
   pio run -e esp32_simball -t upload --upload-port COM9
   build/Release/m3_console                  # (Linux: build/m3_console; build: cmake --workflow --preset default) status once per second; type reset, start, set ..., stop
   ```
4. HIL: `pio run -e esp32 -t upload --upload-port COM9`, then
   ```
   build/Release/m3_verify board               # every scenario on the board (~5 min)
   build/Release/m3_verify board --r33 600     # plus R3.3: 10 min with Wi-Fi traffic
   build/Release/m3_hil --scenario step --board --height-port COM3 --m1-port COM4   # one run, ports by hand
   build/Release/m3_panel                      # fly it by hand
   ```
   Every run restarts the board through its EN pin first, so it starts from power-up. Fault times are
   measured on the M1 serial line (the board's fan_cmd loses its enable flag). The board's USB output is
   saved, and a restart during a run is reported (`board_restarts`).

**With the real M1** connected to GPIO16/17 instead of the adapter, add `--real-m1` (`m3_hil` hold, step,
targets, commands; also a choice in `m3_panel`). Only the heights are simulated: the ball follows the
blower speed M1 reports. **The blower really turns**: secure the rig and keep the E-stop at hand.

Without hardware, on Linux: `build/m3_fake_board` prints the options that connect the tools to a virtual
board through pseudo serial ports.

Wi-Fi does not connect: `pio run -e esp32_wifidiag -t upload` prints the networks the
board sees, the connection attempts and the disconnect reasons on its USB serial (115200).

## Brushless motor rig
`pio run -e esp32_rig -t upload` builds a small firmware of its own (`src/firmware/rig/main.cpp`) for the rig with M1's
`esp32_esc` build. It uses this module's core with `m3_fast_fan` instead of the PID; `esp32` and `esp32_simball` do not
change. Heights and text commands arrive on USB, BOOT starts and stops, `scripts/rig` has the programs for the laptop.
In this build `fan_cmd.bottom_rpm` is a throttle (M1 README, "Brushless motor"). Wi-Fi, M4, M5 and the game board are
not connected.

Flights with the real ball, 29 December 2026 (one rig, one day; recordings are not in the repository):

| | Old blower | Brushless motor |
|---|---|---|
| Rest at 50 cm, mean / largest error | 7.6 / 30.9 cm | 1.3 / 3.6 cm |
| Sine 35..65 cm in 15 s, mean / largest error | not flown | 2.3 / 7.5 cm |
| Ball to hand, 24..80 cm, mean distance | not flown | 4.0 cm |

These flights used the same sources built with the Arduino ESP32 core 4.0.0. A command reaches the ball after about
0.16 s; much stronger gains swing.

### Top cap
A printed cap with 24 holes (`hardware/mechanical/top_cap_50.2mm.stl`, about 42 % open) on the upper end of the tube makes
the ball answer throttle changes and drafts about half as much. The ball lifts at about 1105 us instead of 1085 us; above
1090 us the program takes the settings for the cap by itself (`kapak oto`; `kapak 0` / `kapak 1` choose by hand).
`olc 80` holds the ball at 80 cm, measures for 2 minutes and prints the result.

Flights at 80 cm, 30 December 2026, 120 s each, **one flight per row**, error against the target:

| | Mean | 95 % within | Largest |
|---|---|---|---|
| Open tube | 1.33 cm | 3.2 cm | 6.4 cm |
| Cap | 0.80 cm | 1.6 cm | 2.8 cm |
| Cap, M1 writes every pulse in time, milder gains | **0.26 cm** | 0.7 cm | 1.0 cm |

The boards ran the Arduino IDE build (core 4.0.0) of these sources. That build accepted 1 s without `fan_state`, because
M1 sent only 25 messages/s until its fix; the program here keeps the fixed limit of 100 ms and has not flown yet.

### Fast sine
`sinus T A MID` flies a sine around MID cm, A cm up and down, one turn in T s (`sinus 3 15 50`). `sinus` alone is still the
slow one (35..65 cm, 15 s). `m3_sine` calculates the throttle that the movement needs and sends it 0.116 s ahead; the part of
the error that repeats every turn corrects the next turns. The first 8 turns are for learning. `sinir A MID` gets 7 % faster
step by step until the ball can no longer follow (mean error above 6 % of A), then stays at the last good speed.

Flights with the cap, 30 December 2026, one flight each, error after learning (`sinus 3 15` and `sinus 2 10` flew with an
earlier version that learned only the first harmonic):

| Command | Range, turn | Mean | Largest |
|---|---|---|---|
| `sinus` | 35..65 cm, 15 s | 0.27 cm | 1.3 cm |
| `sinus 3 15` | 35..65 cm, 3 s | 0.38 cm | 1.0 cm |
| `sinus 2 10` | 40..60 cm, 2 s | 0.27 cm | 1.0 cm |
| `sinir 30 50` | 20..80 cm, 2.10 s | 0.55 cm | 1.9 cm |
| `sinir 30 50`, fastest | 20..80 cm, 1.96 s | 1.2 to 1.6 cm | 4.6 cm |
| `sinir 15 45`, fastest | 30..60 cm, 1.36 s | 0.39 cm | 1.4 cm |

The fall sets the limit: the ball hovers at about 1101 us and the motor stops near 1050 us, so a fast sine may go down to
1056 us (1060 us otherwise). Going up, the cap setting's 1160 us was reached below 2 s. These flights used the Arduino IDE
build (core 4.0.0), which accepts 1 s without `fan_state`; the program here keeps the fixed 100 ms and has not flown yet.

### Fast move
With the cap, `hedef` (hand bridge, phone bridge) and the knob move the ball with up to 40 cm/s instead of 10 cm/s. Only
raising the speed limit makes the ball shoot 8 to 16 cm past its target; `m3_move` speeds the target up and slows it down
(1 m/s^2), so the throttle is known in advance and is sent 0.116 s ahead. It starts 6 s after the lift. The launch, the open
tube, `olc`, `kiyas` and the sines are as before. `hizli 0` (motor off) switches it off.

Simulated with the measured ball, 20 to 80 cm: within 2 cm after 1.9 s instead of 5.7 s, 1 cm overshoot instead of 4 cm.

Flights with the cap, the target from the phone app. The times start when the slider starts to move and include its way:

| | 30 December, 10 cm/s | 31 December, fast move |
|---|---|---|
| Moves of 30 to 46 cm, within 2 cm after | 3.0 to 4.6 s | 1.1 to 1.7 s |
| Moves of 52 and 58 cm | not flown | 2.2 to 2.6 s |
| Overshoot | 2.7 to 4.5 cm | mostly below 1 cm, largest 3.8 cm |
| Mean error at rest | 0.33 cm | 0.33 and 0.36 cm |

On 31 December this PlatformIO build flew twice (115 s and 95 s) with the fixed 100 ms `fan_state` limit. The first flight
ended because a hand covered the camera for more than 0.2 s. Hand mode and the knob have not been flown with the fast move.

## Network messages (UDP 5005, JSON; provisional field names)
- in: `command` (M5) → checked, applied, one `ack` per command to the sender; `target_points` (M4) → target buffer
- out: `status` at 30 Hz to the gateway (5010) and M4 (5006), broadcast by default
- a repeated `request_id` is answered with the same ack and not applied twice
- the `target_mm` parameter (hold target by command) is a test convenience added by M3; in the
  documented flow the target comes from M4's `target_points` (hold and wave). In game mode there is
  no target: Start goes straight to Run and the game board's knob sets the bottom blower (0 rpm, or
  800 + knob × (n_max − 800) / 1000; 0 rpm when not playing or after 200 ms without `game_out`).
  The HIL scenarios and the panel use `target_points`.
- JSON is parsed on core 0; only structs reach the control task (R3.3)
- `status.diag`: `lat_max_us` (height received → fan_cmd written, worst case), `lat_over_5ms`,
  `heights_lost`, `net_bad` — the R3.3 measurement uses these on the real board

## Requirement traceability
See [REQUIREMENTS_TRACEABILITY.md](REQUIREMENTS_TRACEABILITY.md) for acceptance criteria, the latest reported Windows evidence and the distinction between software coverage and full documented HIL acceptance. The table below is a coverage summary, not a declaration that every requirement is fully verified.

| Req | Level | Tests | Issue | State |
|---|---|---|---|---|
| R3.1 PID | S | `test_pid` | #13 | pass (native) |
| R3.2 states, reset | S | `test_fsm`, HIL failure scenarios | #14 | pass (native/virtual; board 2026-12-02) |
| R3.3 height → fan_cmd ≤ 5 ms with Wi-Fi | S (board) | `m3_verify board --r33 600` | #15 | pass (board 2026-12-02: 2.18 ms max, 0 above 5 ms, 0 lost, 10 min with Wi-Fi load) |
| R3.4 fan_cmd every 10 ms | S | `test_ctrl`, board run | #15 | pass (board 2026-12-02: ~120 /s for 600 s; max interval seen by the computer 15.8 ms incl. USB adapter) |
| R3.5, R3.6 timeout, raw fallback, bridged | S | `test_height_gate`, `test_ctrl`, HIL | #16 | pass (native/virtual; board 2026-12-02: 191.7 / 194.2 ms) |
| R3.7, R3.10 targets, commands | S | `test_target_buffer`, `test_command`, `test_net`, HIL | #17 | pass (native/virtual; board 2026-12-02) |
| R3.8, R3.9 hold, step, robustness | S | `test_ctrl`, HIL, `standins/tuning` | #18 | pass (native/virtual; board 2026-12-02) |
| R3.11 faults, stuck ball | S | `test_ctrl`, `test_stuck`, HIL | #19 | partial: software fault tests and conditional stuck warning pass; timing origin needs documented agreement; board 2026-12-02: M1 fault 7.3, E-stop 7.4, fan_state lost 96.5 ms |
| R3.12 real ball | R | — | #21 | not run (rig) |
| R3.13 Windows and Linux | S | `cmake --workflow --preset default`, CI | #20 | partial: local Windows pass, prior CI on both; current clean checkout and CI pending |

## Control decisions
- **Gains** kp 1.8, ki 0.8, kd 0.5 (`standins/tuning/tune_gains.c`): R3.9 worst case over 27 model
  corners × 3 heights: mean 3.2 mm, swing 20.6 mm; T3.8 step: overshoot 40 mm, settled in 3.4 s.
  A middle choice: kd 0.7 was slightly better on M2's filtered height but swung up to 120 mm on raw heights only.
- **Target ramp** 250 mm/s (`target_rate_mm_s`): a step command becomes a ramp; after the launch the ramp
  starts at the ball and catches a ball that is already ahead. M4 waves (≤ 190 mm/s) are not changed.
- **M2 stand-in sends a filtered height** as M2 does, with a filter that is deliberately weaker than M2's
  own pass conditions (R2.5: 0.62 > 0.5; R2.4: 6.5 > 5 mm RMS; R2.10: lag 6 ms), checked in `tests/host/test_hil`.
- **Stuck-ball warning (T3.11b):** in the current implementation, the 3.5 s are counted from the moment all conditions hold
  (wanted speed ≥ 90 % of n_max), team decision 25.11.2026. With the current gains the speed reaches
  90 % about 26 s after the ball sticks. This does not establish a warning within 3.5 s of the initial obstruction; the timing origin must be explicitly agreed against T3.11b before claiming full acceptance.
- **Launch push** starts at 1.15 × hover and rises at 2000 rpm/s up to n_max until the ball lifts,
  so the ball lifts even when the hover speed is 30 % off the model.

## Known limits
- Without the filtered height (raw only, 5 mm noise) the ball is held but swings 60–90 mm (reported by
  the R3.6 test, not a pass condition). Safety is unaffected.
- After a launch to 300 mm the ball rises to about 480 mm before settling (about 2 mm at 500 mm).
  First real flights: launch to a mid height (about 500 mm), keep targets within 400–600 mm, E-stop at
  hand; soften `launch_ramp_rpm_s` once M4's fitted hover speed is known (R3.12).
- The HIL tools open serial ports without toggling DTR/RTS, which on an ESP32 dev board would reset it.
- **Brownout:** on the first board run the ESP32 restarted with "Brownout detector was triggered" when
  Wi-Fi transmitted. Wi-Fi power is now 11 dBm (`M3_WIFI_TX_POWER`); use a direct USB port and a good
  cable. On the rig the board gets its own 5 V branch (Section 3.2).
- **Fixed after the first board run:** heights and fan_state reach the control task from two rx tasks,
  so a message can be a few ms "newer" than the next call's time; plain unsigned differences then
  looked like expired timeouts (false `fan_state_lost`). All elapsed times now go through
  `m3_elapsed_ms()` (`src/core/m3_core/m3_time.h`); `test_R3_5_and_R3_11_receive_times_slightly_out_of_order_no_false_fault`.

## Next
- Preserve a curated, commit-identified evidence snapshot or CI artifact; `reports/generated/` is local-only.
- Confirm the stuck-ball timing origin against T3.11b and complete the current clean-checkout Windows/Linux CI.
- Rehearse the virtual demo and the documented December 4 real-board HIL demo (Section 6.6) separately; use the virtual version only as a clearly labelled fallback when hardware is unavailable.
- Verify game-board UART and fan_config on the current physical ESP32; agree M1 configuration policy.
- Repeat real-board latency and safety measurements against strict limits; confirm physical UART timing.
- Adopt the frozen shared contract (issue #1) for payload layouts and JSON names

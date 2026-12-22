# M3 — Control Firmware

**Team:** Rüya Koçak, Yusuf Batuhan Işık, Adem Erkiletlioğlu, Umutcan Çetin

**Stack:** C (hardware-free core) and C++ (ESP32 glue) with PlatformIO; Python for the HIL simulator and reports.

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
| `tests/python/` | Contract mirror, HIL scenarios against the virtual board, M2 stand-in check |
| `tests/run_all.py` | The single command (R3.13) |
| `standins/hil/` | HIL simulator playing M1, M2, M4 and the M5 operator; live plot |
| `standins/vboard/` | Virtual board: the same `src/core` code behind stdin/stdout, so the HIL simulator runs without a board |
| `standins/m2/` | M2 stand-in filter for the tests (weaker than M2's own R2.4/R2.5 limits) |
| `standins/tuning/` | Gain search over R3.9 and T3.8 |
| `fixtures/` | Contract test vectors (C and Python produce the same bytes) |
| `config/` | `hil_config.example.json` (copy to `hil_config.json` for your ports; that copy is not committed) |
| `reports/` | Curated reports and plots; `reports/generated/` is local output and not committed |

`src/core` never calls hardware; time is always passed in. PlatformIO's folders are renamed in
`platformio.ini` because the repository `.gitignore` ignores every `lib/` folder.

## Run and test (Windows and Linux)
Requirements: Python 3.11+, `gcc` on PATH (MinGW-w64 recommended on Windows), and Tk for the GUI. Use a normal PowerShell on Windows and activate an existing virtual environment (or create one first). From this folder:

```
python -m pip install -r requirements.txt
python tests/run_all.py                # firmware build + native tests + HIL on the virtual board + report
python tests/run_all.py --no-firmware  # skip the ESP32 build (no toolchain download)
```

The report goes to `reports/generated/report_<os>_<time>_<id>.md`: commit and environment, every
requirement with its tests and result, the HIL measurements against their limits, and one plot per
scenario. Each report links to its own run directory with JUnit results, virtual HIL JSON, CSV
traces and plots. The software gate returns a failing exit code when required checks or evidence
are missing or fail. The first firmware build downloads the ESP32 toolchain.
CI: `.github/workflows/m3-control-firmware.yml` runs the same command on `ubuntu-latest` and `windows-latest`.

### C build with CMake (no Python, no PlatformIO)
CMake 3.25+ and a C compiler (gcc, clang or MSVC). From this folder:

```
cmake --workflow --preset default      # builds the core, vboard, m3_tune and the native tests, runs the tests
```

It builds `build/` (`build/Release/` with Visual Studio): the core library from `src/core`, the
virtual board `vboard`, the HIL simulator `m3_hil`, the gain tuning `m3_tune` and one test program
per `tests/native/test_*` folder, the same tests as `pio test -e native` (Unity 2.6.1 is downloaded
at the first configure). CTest also runs twelve HIL scenarios on the virtual board.
The ESP32 firmware is still built with PlatformIO.

`m3_hil` is the C replacement of `hil_sim.py`, scenario by scenario; so far `hold`, `step`,
`targets`, `commands` and the seven failures (`camera_loss`, `bridged_only`, `repeated_frame`, `m2_restart`, `m1_fault`, `estop`,
`fan_state_lost`) on the virtual board, with the same inputs, measurements and limits:

```
build/Release/m3_hil --scenario step --seed 13 --output-dir reports/generated
build/Release/m3_hil --scenario hold --noise-mm 5 --drop 0.05 --duration 35 --seed 7 --output-dir reports/generated
build/Release/m3_hil --scenario camera_loss --duration 16 --fault-at 10 --seed 12 --output-dir reports/generated
```

It prints each check (PASS/FAIL) and the result as JSON, writes the JSON and a 10 ms CSV trace to
`--output-dir`, and exits 0 only if every check passed.

### HIL simulator without a board
```
# Linux / Git Bash
gcc -O2 -std=gnu11 -Isrc/core/contract -Isrc/core/m3_core standins/vboard/vboard.c src/core/contract/*.c src/core/m3_core/*.c -lm -o vboard
# Windows PowerShell
gcc -O2 -std=gnu11 -Isrc/core/contract -Isrc/core/m3_core standins/vboard/vboard.c (Get-ChildItem src\core\contract\*.c, src\core\m3_core\*.c).FullName -lm -o vboard

python standins/hil/hil_sim.py --virtual ./vboard --scenario step --plot
python standins/hil/live_plot.py reports/generated/hil_step_virtual_<time>.csv   # redraw a saved run
```

Scenarios: `hold`; `step` (M4 stand-in holds 500 mm, moves to 300 mm, then the measured 30 → 50 cm step; T3.8);
`targets` (M4 wave, clock offset, random network delay up to 150 ms; T3.7); `commands` (live changes
and refusals while flying; T3.10); failures `camera_loss`, `bridged_only`, `m1_fault`, `estop`,
`fan_state_lost`, `repeated_frame`, `m2_restart` (failure at 10 s, cause cleared at 11 s, Reset/Start at 12 s; T3.2, T3.5, T3.6, T3.11).
Automated scenarios send JSON Reset and Start commands, as M5 would. The manual scenario waits for the operator. `--plot` needs matplotlib.

### Control panel (demo)
```
python standins/hil/hil_sim.py --scenario manual --plot                    # real board
python standins/hil/hil_sim.py --virtual ./vboard --scenario manual --plot # no board
```
Live plots on the left; on the right a panel that **stands in for the M5 operator and M4** (it is
not the M5 dashboard): Reset / Start / Stop as JSON commands; the hold level as M4's `target_points`
(slider, or Up/Down ±50 mm); failure switches for the simulated camera and M1 (camera off, bridged only,
fan_state off, M1 fault, E-stop); the board's status (state, fault cause, target, R3.3 worst latency).
Keys: Up/Down level, s Stop, g Start. Closing the window ends the run.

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
   UDP 5010 allowed for Python in the firewall.
2. Copy `config/hil_config.example.json` to `config/hil_config.json` and set `height_port` (board)
   and `m1_port` (adapter), `game_port` (second adapter). `board_ip: auto` takes the address from
   the board's status.
3. First check, simulated ball inside the board:
   ```
   python -m platformio run -e esp32_simball -t upload --upload-port COM9
   build/Release/m3_console                  # (Linux: build/m3_console; build: cmake --workflow --preset default) status once per second; type reset, start, set ..., stop
   ```
4. HIL: `python -m platformio run -e esp32 -t upload --upload-port COM9`, then
   ```
   python standins/hil/run_board_hil.py            # every scenario on the board (~5 min)
   python standins/hil/run_board_hil.py --r33 600  # plus R3.3: 10 min with Wi-Fi traffic
   ```
   Every run restarts the board through its EN pin first, so it starts from power-up. Fault times are
   measured on the M1 serial line (the board's fan_cmd loses its enable flag). The board's USB output is
   saved, and a restart during a run is reported (`board_restarts`).

Wi-Fi does not connect: `python -m platformio run -e esp32_wifidiag -t upload` prints the networks the
board sees, the connection attempts and the disconnect reasons on its USB serial (115200).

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

## Verification Center (stand-alone demo)

From the module directory, with dependencies installed and GCC/Tk available:

```sh
python -m unittest discover -s verification_ui -p "test_*.py"
python verification_ui/app.py             # live panel launcher
python verification_ui/app.py --advanced  # full Verification Center
```

Select **Sanal kart** for a hardware-free demo. In the full Verification Center, the **Test Laboratory** exposes presets, editable simulation inputs and fixed verification suites. Results open in **Evidence and Graphs** with their exact artifacts. **Live Control** launches the same HIL operator and sends parameter commands through the M5 stand-in. See [verification_ui/README.md](verification_ui/README.md). Historical snapshots can lack their original CSV traces. The extended suites run in CI. Physical HIL runs separately.

## Requirement traceability
See [REQUIREMENTS_TRACEABILITY.md](REQUIREMENTS_TRACEABILITY.md) for acceptance criteria, the latest reported Windows evidence and the distinction between software coverage and full documented HIL acceptance. The table below is a coverage summary, not a declaration that every requirement is fully verified.

| Req | Level | Tests | Issue | State |
|---|---|---|---|---|
| R3.1 PID | S | `test_pid` | #13 | pass (native) |
| R3.2 states, reset | S | `test_fsm`, HIL failure scenarios | #14 | pass (native/virtual; board 2026-12-02) |
| R3.3 height → fan_cmd ≤ 5 ms with Wi-Fi | S (board) | `run_board_hil.py --r33 600` | #15 | pass (board 2026-12-02: 2.18 ms max, 0 above 5 ms, 0 lost, 10 min with Wi-Fi load) |
| R3.4 fan_cmd every 10 ms | S | `test_ctrl`, board run | #15 | pass (board 2026-12-02: ~120 /s for 600 s; max interval seen by the computer 15.8 ms incl. USB adapter) |
| R3.5, R3.6 timeout, raw fallback, bridged | S | `test_height_gate`, `test_ctrl`, HIL | #16 | pass (native/virtual; board 2026-12-02: 191.7 / 194.2 ms) |
| R3.7, R3.10 targets, commands | S | `test_target_buffer`, `test_command`, `test_net`, HIL | #17 | pass (native/virtual; board 2026-12-02) |
| R3.8, R3.9 hold, step, robustness | S | `test_ctrl`, HIL, `standins/tuning` | #18 | pass (native/virtual; board 2026-12-02) |
| R3.11 faults, stuck ball | S | `test_ctrl`, `test_stuck`, HIL | #19 | partial: software fault tests and conditional stuck warning pass; timing origin needs documented agreement; board 2026-12-02: M1 fault 7.3, E-stop 7.4, fan_state lost 96.5 ms |
| R3.12 real ball | R | — | #21 | not run (rig) |
| R3.13 Windows and Linux | S | `tests/run_all.py`, CI | #20 | partial: local Windows pass, prior CI on both; current clean checkout and CI pending |

## Control decisions
- **Gains** kp 1.8, ki 0.8, kd 0.5 (`standins/tuning/tune_gains.c`): R3.9 worst case over 27 model
  corners × 3 heights: mean 3.2 mm, swing 20.6 mm; T3.8 step: overshoot 40 mm, settled in 3.4 s.
  A middle choice: kd 0.7 was slightly better on M2's filtered height but swung up to 120 mm on raw heights only.
- **Target ramp** 250 mm/s (`target_rate_mm_s`): a step command becomes a ramp; after the launch the ramp
  starts at the ball and catches a ball that is already ahead. M4 waves (≤ 190 mm/s) are not changed.
- **M2 stand-in sends a filtered height** as M2 does, with a filter that is deliberately weaker than M2's
  own pass conditions (R2.5: 0.62 > 0.5; R2.4: 6.5 > 5 mm RMS; R2.10: lag 6 ms), checked in `tests/python/test_m2_standin.py`.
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

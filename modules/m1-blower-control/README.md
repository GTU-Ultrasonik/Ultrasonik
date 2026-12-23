# M1 — Blower Speed Control and Safety

**Team:** Efe Kaya, Ümit Gül, Ömer Faruk Gedikli, Hamdi Enes Taşınma

**Stack:** C (hardware-free core) and C++ (ESP32 glue) with PlatformIO; Python for the characterization tool,
the virtual board link, the demo and the report.

**Status:** all S-level requirements (R1.1, R1.4, R1.6–R1.11, R1.13) pass against the simulated blower
(`python tests/run_all.py`, macOS during development; CI runs the same command on Windows and Linux). Both
firmware builds compile. **Not run:** the B tests R1.2, R1.3, R1.5, R1.4(d), R1.8(e) (driver board, blowers,
pulse generator, oscilloscope) and the rig test R1.12. The firmware has not run on a board yet. Design notes and
open points for whoever continues: [HANDOFF.md](HANDOFF.md).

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
| `tests/native/` | Unity tests, one folder per requirement; names carry the ID (`test_R1_4a_...`) |
| `tests/python/` | The tool against the virtual board (R1.11), tool ↔ board frames (R1.13) |
| `tests/run_all.py` | The single command (R1.13) |
| `standins/vboard/` | Virtual board: the same core + simulated blower behind stdin/stdout, simulated time |
| `tools/` | `characterize.py` (R1.11), `demo.py` (module demo), `m1link.py` (links + stand-in M3) |
| `config/` | `m1_config.example.json` (ports; the limits are in the firmware, never in a config file) |
| `reports/` | Curated reports; `reports/generated/` is local output and not committed |

## Install, run and test (Windows and Linux)
Requirements: Python 3.11+, `gcc` on PATH (MinGW-w64 on Windows). From this folder:

```
python -m pip install -r requirements.txt
python tests/run_all.py                # firmware builds + native tests + tool tests + report
python tests/run_all.py --no-firmware  # skip the ESP32 builds (no toolchain download)
```

The report goes to `reports/generated/report_<os>_<time>.md`: commit and environment, every requirement with its
tests and result, the measured values against their limits, the demo timeline and the dataset plots. CI:
`.github/workflows/m1-blower-control.yml` runs the same command on `ubuntu-latest` and `windows-latest`.

### Characterization tool (R1.11)
```
python tools/characterize.py                          # virtual board: blower plan, 3 repetitions, ~1 s
python tools/characterize.py --port COM7              # real board (or the esp32_simblower build), real time
python tools/characterize.py --port COM7 --heights 5011 --plan ball --out <blower dataset folder>
                                                      # on the rig with M2's heights: ball tests, added to it
python tools/characterize.py --validate reports/generated/dataset_<time>
```
`--plan blower` (default) needs no ball. `--plan ball` needs the ball, M2's heights and the folder of a blower
run; it adds its runs to that folder. `--plan all` runs both in one go.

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
with the shared contract validator (`shared/contract/python`) and the summaries with the M1 checks.

### Demo (December 4)
```
python tools/demo.py                       # virtual board, live plots, paced in real time
pio run -e esp32_simblower -t upload        # firmware with the simulated blower on the board, then:
python tools/demo.py --port COM7           # the same scenes against the board (USB serial)
```
Scenes: power-up (off), re-arm, speed steps 30 → 70 → 50 → 30 %, link loss, commands again (still off),
absurd limits, speed signal cut (fault), E-stop; each prints the expected and the reported state.

### Real board
`pio run -e esp32 -t upload`. Wiring in `src/firmware/m1_pins.h` (provisional): M3 link on UART2 GPIO16/17,
PWM 25 kHz on GPIO25 (bottom) / 26 (top), enables GPIO27 / 14, speed signal GPIO34 (pull-up on the driver board),
E-stop state GPIO35, heartbeat GPIO32. The USB serial prints one status line per second.

## Requirement traceability
| Req | Level | Tests | Issue | State |
|---|---|---|---|---|
| R1.1 speed step ≤ 500 ms, overshoot < 15 % | S | `test_step` | #2 | pass (210 ms, 2.1 %; ±20 % model error: ≤ 375 ms, ≤ 8 %) |
| R1.2 real blower holds speed | B | `characterize.py --port` | #33 | not run (open-loop S part passes: 0.1 % on the nominal curve) |
| R1.3 speed within 2 %, 0 rpm in 200 ms | B | pulse generator | #33 | not run (computation passes natively) |
| R1.4 outputs off ≤ 100 ms without valid commands | S (+B d) | `test_link` | #3 | pass (98 ms; repeated frame; new session) |
| R1.5 hardware watchdog | B | driver board | #4 | not run (heartbeat stops ≤ 95 ms natively) |
| R1.6 limits | S | `test_limits` | #3 | pass (≤ 900 ‰, rate limit kept, 60 s fuzz) |
| R1.7 corrupted frames | S | `test_frames` | #3 | pass (6000+ corrupted in 10 min, 0 acted on) |
| R1.8 faults, latched, safe start | S (+B e) | `test_faults` | #2 | pass (500 ms / 294 ms; no power rise on a cut wire) |
| R1.9 E-stop ≤ 20 ms | S | `test_estop` | #5 | pass (10 ms) |
| R1.10 fan_state 100 Hz, top level | S | `test_state` | #5 | pass (no gap > 21.3 ms with a jittering loop) |
| R1.11 tool, valid dataset | S | `test_R1_11_characterization` | #6 | pass (virtual board) |
| R1.12 rig dataset | R | `characterize.py --port --heights` | #35 | not run (rig) |
| R1.13 Windows and Linux | S | `tests/run_all.py`, CI | #7 | pass on macOS; CI pending first run |

Values from the development run; the report of each run is the evidence.

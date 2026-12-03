# M5 — Message Contract, Gateway, Dashboard and Game

**Team:** Mustafa Yıldız, Mert Sefa Yavuz, Efe Kaya, Ümit Gül

**Stack:** Python 3.11+ (asyncio, aiohttp), TypeScript (Vite, uPlot), C99 (game logic), Playwright (browser tests)

**Status:** the S-level requirements R5.1–R5.13 pass on Linux with M5's own stand-ins (mock modules,
recorded sessions, the virtual game board); see the report under `reports/`. Windows runs in CI
(`.github/workflows/m5-gateway-dashboard-game.yml`).
**Not done yet:** B/R evidence on the real game board (the firmware is written for the parts below but
has not run on the board yet) and on the rig (IT-07, issue #38).

## What is here

| Path | Contents |
|---|---|
| [`../../shared/contract/`](../../shared/contract/) | The message contract v1.0.0 (owned by M5): spec, Python and C/C++ codecs, vectors, validator |
| `src/gateway/` | Gateway: UDP from M2/M3/M4, HTTP + WebSocket for browsers, command routing, session log, replay, trace |
| `src/dashboard/` | Dashboard (Vite + TypeScript + uPlot) and its browser tests (Playwright) |
| `src/game/core/` | Obstacle game logic in C99, no hardware calls (runs on the game board and natively) |
| `src/game/firmware/`, `src/game/platformio.ini` | Game board firmware (ESP32): pins in `game_config.h`, everything else in the core |
| `standins/mock_modules.py` | Mock M2, M3, M4 generated from the contract: send data, answer every command |
| `standins/dev_stack.py` | Gateway + mock modules in one process: the demo without the rig |
| `standins/watch.py` | Live terminal view of the gateway: commands, acks, markers, status every second |
| `standins/control_board_script.py` | Plays M3 for the game board (virtual board or a real one on a serial port) |
| `standins/vgame/` | Virtual game board: the real game logic over contract frames on stdin/stdout |
| `standins/record_demo_session.py` | Records `fixtures/session_demo.jsonl` (known changes at known times) |
| `fixtures/session_demo.jsonl` | Recorded session used by the replay, marker and trace tests |
| `tests/run_all.py` | **The single command** (R5.13) |
| `tests/python/`, `tests/native/`, `src/dashboard/tests/` | Gateway/replay/trace/game-board tests, native game tests, browser tests |
| `config/gateway.example.json` | Copy to `config/gateway.json` (not committed) and set the module addresses |
| `reports/` | Curated test reports; `reports/generated/` is local output and not committed |

## Install (Windows and Linux)

Python 3.11+, Node.js 20+, and `gcc`/`g++` on PATH (MinGW-w64 on Windows). From this folder:

```
python -m pip install -r requirements.txt
cd src/dashboard
npm ci
npx playwright install chromium
npm run build
cd ../..
```

## Run

Demo without the rig (gateway + mock modules), then open http://localhost:8080/ :

```
python standins/dev_stack.py
```

On the rig (real modules; set their addresses in `config/gateway.json`):

```
python src/gateway/server.py --config config/gateway.json
```

Replay a session (no command can reach a module in replay mode):

```
python src/gateway/server.py --replay logs/session_2026-12-04_14-30-05.jsonl
python standins/dev_stack.py --replay fixtures/session_demo.jsonl --loop
```

A readable live view in a second terminal (commands, acks, markers, and a status line every second):

```
python standins/watch.py
```

Dashboard-to-ball trace (IT-07) for a parameter change in a log:

```
python src/gateway/trace.py logs/session_....jsonl --param target_mm --out reports/generated/trace
```

A full game against the control-board script, on the virtual game board:

```
python standins/control_board_script.py --virtual --seconds 60 --auto --dodge-until 30 --ascii
```

Session logs go to `logs/` as `session_YYYY-MM-DD_HH-MM-SS.jsonl`. Every message at full rate
with the gateway's receive time, plus every command and marker. Check any log, dataset or
model file against the contract with `python -m ultrasonik_contract FILE` from
`shared/contract/python`.

## Test (R5.13)

```
python tests/run_all.py                # everything, quick durations (about 4 min)
python tests/run_all.py --long         # the documented durations (R5.3 and R5.9 run 10 min each)
python tests/run_all.py --no-browser   # without Node.js / the browser
```

The report goes to `reports/generated/report_<os>_<time>.md`. It lists the commit and environment, then every requirement with its test, limit, measured value and result.

| Req | How it is tested |
|---|---|
| R5.1 | `shared/contract/tests/run_tests.py`: Python, C++ and C99 against the same vectors; 1000 corrupted frames; duplicates, old and restarted sessions |
| R5.2 | 10 000 malformed and random datagrams, directly and over UDP; live data continues |
| R5.3 | Two browsers on live mock data: 95th-percentile delay and growth |
| R5.4 | Every command type to the mock modules; a silent mock gives "unconfirmed" at 500 ms |
| R5.5 | Two browsers compete for control (Python and Playwright); a stopped mock is shown offline |
| R5.6 | Record → replay → record again: same messages and order, timing error; commands during replay never sent |
| R5.7 | Gateway stopped and restarted during a run: mocks unaffected, new log, browsers live again |
| R5.8 | Playwright: every parameter pending → confirmed; refused and unconfirmed shown and reverted; buttons per state |
| R5.9 | Playwright on a replay: markers at the right sample, CSV and PNG, memory; trace on a live and a recorded session |
| R5.10–R5.12 | Native game tests and the virtual game board driven by the control-board script |

## Game board

Parts: ESP32 DevKit (30 pins), 7 × WS2812 strips of 8 LEDs (one strip per column), 2 push
buttons, TMB12A05 active buzzer with a BC337, 470 µF capacitor, 10 kΩ potentiometer (stand-in),
5 V from the LM2596 regulator (or USB on the bench). Pins are set in `src/game/firmware/game_config.h`.

| ESP32 pin | Connected to |
|---|---|
| GPIO16 (RX2) | control board TX (game_out ← game_in link), common GND |
| GPIO17 (TX2) | control board RX |
| GPIO13 | 220 Ω → DIN of the first LED strip (column 1, next to the tube; LED 0 at the bottom) |
| GPIO32 / GPIO33 | button "up" / "down" to GND (internal pull-ups) |
| GPIO25 | 220 Ω → BC337 base; emitter GND; collector → buzzer (−); buzzer (+) → 5 V |
| GPIO34 | potentiometer wiper (ends to 3.3 V and GND), `esp32_knob` build only |
| 5 V, GND | LED strips (470 µF across 5 V/GND at the first strip), buzzer; all grounds common |

The strips are chained DOUT → DIN from column 1 to column 7. If they are mounted the other way
round or every second strip upside down, set `GAME_LED_FIRST_COL` / `GAME_LED_SERPENTINE`. At
power-up every column lights from bottom to top in order 1 to 7, which is the wiring check.
The 3.3 V data signal usually drives 5 V WS2812s; if the display flickers, add a 74AHCT125 buffer.

```
cd src/game
pio run -e esp32 -t upload          # game board, linked to the control board
pio run -e esp32_knob -t upload     # alone: the potentiometer is the ball height
pio device monitor                  # status line every second
```

With a CP2102 on GPIO16/17 (crossed, common GND) the computer plays the control board:
`python standins/control_board_script.py --port COM5`.

## Game rules (as built)

The usable height range in `game_in` is split into 8 equal levels. The ball's level comes from its height, with a hysteresis of 15 % of a level so a ball near a border does not flicker. Each button press moves the target level by one. The first press in "waiting" starts a 3 s countdown. Obstacles appear in column 7 at random levels and step toward the tube every `2000 / obstacle_speed` ms. An obstacle that reaches column 1 at the ball's level is a hit: the buzzer sounds, `game_out` reports the hit at once, and M3 stops the blowers. An obstacle that passes without a hit adds one to the score. With no fresh `game_in` for 200 ms (or an invalid height) the game pauses, and it resumes when data returns. After a hit, any button (after 1 s) starts a new game.

## Open points for the team

- **Contract freeze:** `shared/contract/protocol.md` v1.0.0 is *proposed for freeze*. The byte layouts are exactly M3's current ones, so M3 is already compatible. M1, M2, M3 and M4 should confirm before the status changes to frozen.
- **Game board firmware:** written for the parts above and checked for syntax; the ESP32 build runs in CI (PlatformIO could not download the toolchain in the environment it was written in). First flash: check the column order with the power-up test.
- **Twin:** the dashboard mounts M4's twin from `twin/twin.js` (if present) in its own error box, and passes it every gateway frame (read-only).

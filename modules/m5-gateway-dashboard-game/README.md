# M5 — Message Contract, Gateway, Dashboard and Game

**Team:** Mustafa Yıldız, Mert Sefa Yavuz, Efe Kaya, Ümit Gül

**Stack:** C99 for the gateway, stand-ins, tests and game logic. The default dashboard runs C
compiled to WebAssembly with clang and a small JavaScript host. The game board uses C++17
(Arduino, PlatformIO). The optional Studio demo uses HTML, CSS and JavaScript with WebGL.

**Status:** the S-level requirements R5.1–R5.13 pass with M5's own stand-ins (mock modules,
recorded sessions, the virtual game board); CI runs the single command on Windows and Linux
(`.github/workflows/m5-gateway-dashboard-game.yml`).
**Not done yet:** B/R evidence on the real game board and on the rig (IT-07, issue #38).

## What is here

| Path | Contents |
|---|---|
| [`../../shared/contract/`](../../shared/contract/) | The message contract v1.2.0 (owned by M5): spec, C/C++ code, generated tables, vectors, validator |
| `src/common/` | Event loop and platform layer (Windows and POSIX), WebSocket pieces, serial port, software renderer, fonts, PNG encoder |
| `src/gateway/` | Gateway: UDP from M2/M3/M4, HTTP + WebSocket for browsers, command routing, session log, replay; `trace` (IT-07) |
| `src/dashboard/` | Dashboard core in C (`dash.c`), its WebAssembly host (`dash_wasm.c`) and the page (`web/`) |
| `src/game/core/` | Zone game logic in C99, no hardware calls (runs on the game board and natively) |
| `src/game/firmware/`, `src/game/platformio.ini` | Game board firmware (ESP32): pins in `game_config.h`, everything else in the core |
| `standins/mock.c`, `mock_modules_main.c` | Mock M2, M3, M4 built on the contract tables: send data, answer every command |
| `standins/dev_stack.c` | Gateway + mock modules in one process and one event loop: the demo without the rig |
| `standins/watch.c` | Live terminal view of the gateway: commands, acks, markers, status every second |
| `standins/board_script.c` | Plays M3 for the game board (virtual board in-process, or a real one on a serial port) |
| `standins/vgame/` | Virtual game board: the real game logic driven in-process over contract frames |
| `standins/record_demo_session.c` | Records `fixtures/session_demo.jsonl` (known changes at known times) |
| `fixtures/session_demo.jsonl` | Recorded session used by the replay, marker and trace tests |
| `tests/` | Gateway, dashboard, game-board and native game tests, `dash_shot` (renders the dashboard to a PNG), `m5_report` |
| `config/gateway.example.json` | Copy to `config/gateway.json` (not committed) and set the module addresses |
| `reports/` | Curated test reports; `reports/generated/` is local output and not committed |

## Install (Windows and Linux)

CMake 3.25+, a C/C++ compiler (gcc/g++, MinGW-w64 on Windows), Ninja, and clang with `wasm-ld`
for the dashboard (LLVM; on Windows `winget install LLVM.LLVM`, on Ubuntu `apt install clang lld`).
Without clang everything builds except the browser dashboard.

## Build and test: one command (R5.13)

From the repository root:

```
cmake --workflow --preset default     # configure, build every part, run every test (about 2 min)
cmake --workflow --preset long        # the documented durations (R5.3 and R5.6 run longer)
```

The programs are in `build/modules/m5-gateway-dashboard-game/` (`.exe` on Windows), the
dashboard page in `build/web/`, and the report in `reports/generated/report_<os>_<time>.md`:
every requirement with its test, limit, measured value and result.

## Run

### Studio simulation

From the repository root with Ninja, clang and wasm-ld on PATH, run

```
cmake --preset default -G Ninja
cmake --build build --target studio
build/modules/m5-gateway-dashboard-game/dev_stack --http-port 8081 --zone-demo --web-dir build/site --no-log
```

Open http://127.0.0.1:8081/ in a WebGL browser. On Windows, append `.exe` to the program name
or run `modules/m5-gateway-dashboard-game/src/dashboard/studio/Start-Studio.ps1` after building.
The target uses the existing twin build and stages a separate site. The default panel stays on port 8080.

1. Choose **Take control**, then **Reset** if the virtual board shows a power-up fault.
2. Select **Game** while idle and press **Start**. The automatic player aims at each new zone.
   The C game core handles the countdown, zone boundaries, scoring and 60-second round.
3. Press **V** to switch between the full rig and ball tracking. Drag to rotate, scroll to zoom,
   and use the expand button for a larger view. **Esc** restores the panels.
4. Check the seven strips against the simulated status. Orange indicates countdown, green marks
   the target boundaries, blue means the ball is inside, and red marks the end of the round.

Studio is a stand-alone simulation. Its LED display represents game state and cannot verify
physical lights. The viewer uses the existing browser twin's WebAssembly rendering interface.

### Default dashboard

Demo without the rig (gateway + mock modules), then open http://localhost:8080/ (another port with
`--http-port 8090` when 8080 is taken). Before a demo, `cmake --build build --target twin` once puts
M4's 3D twin into the dashboard:

```
build/modules/m5-gateway-dashboard-game/dev_stack
```

On the rig (real modules; set their addresses in `config/gateway.json`):

```
build/modules/m5-gateway-dashboard-game/gateway --config modules/m5-gateway-dashboard-game/config/gateway.json
```

Replay a session (no command can reach a module in replay mode):

```
build/modules/m5-gateway-dashboard-game/gateway --replay modules/m5-gateway-dashboard-game/logs/session_2026-12-04_14-30-05.jsonl
build/modules/m5-gateway-dashboard-game/dev_stack --replay modules/m5-gateway-dashboard-game/fixtures/session_demo.jsonl --loop
```

A readable live view in a second terminal (commands, acks, markers, a status line every second):

```
build/modules/m5-gateway-dashboard-game/watch
```

Dashboard-to-ball trace (IT-07) for a parameter change in a log (writes `.md`, `.csv`, `.png`):

```
build/modules/m5-gateway-dashboard-game/trace modules/m5-gateway-dashboard-game/fixtures/session_demo.jsonl --param target_mm --out trace
```

A full zone game on the virtual game board (an automatic player turns the knob):

```
build/modules/m5-gateway-dashboard-game/board_script --virtual --auto --ascii
```

Session logs go to `modules/m5-gateway-dashboard-game/logs/` as `session_YYYY-MM-DD_HH-MM-SS.jsonl`:
every message at full rate with the gateway's receive time, plus every command and marker.
Check any log, dataset or model file against the contract with `build/shared/contract/uc_validate FILE`.

## How it is made fast (C and full control)

- **One thread, one `poll()`**: the gateway, the mocks and dev_stack run in an event loop that
  sleeps exactly until the next timer or socket event; nothing wakes up just to check. On
  Windows the loop asks for a 1 ms system timer.
- **Parse once, never re-encode**: a datagram is parsed into a fixed token array on the stack,
  validated in one pass against constant tables generated from `contract.json` at build time,
  and kept as its canonical text. The log line, the forwarded data and the WebSocket frame are
  built by copying that text.
- **Encode and frame once**: a broadcast is serialized once and the same WebSocket frame bytes
  are appended to every browser's buffer; a slow browser skips live data, never events.
- **No allocation on the hot path**: fixed arrays for clients, pending commands and the newest
  message per sender; the session log is written through a 256 KB buffer.
- **Dashboard drawn by C**: an immediate-mode UI over a software renderer; a frame is drawn only
  when something changed. Dense series are drawn as one min/max span per pixel column, so
  30 000 points cost one pass. The dashboard's memory is fixed at build time (a 15 min ring
  buffer); CSV and PNG are encoded in C.
- **Table-driven CRC-16** on the boards (one lookup per byte instead of eight shift steps).

## Tests

| Req | How it is tested |
|---|---|
| R5.1 | `shared/contract/tests`: C and C++ against the same vectors; 1000 corrupted frames; duplicates, old and restarted sessions; JSON messages and their canonical bytes |
| R5.2 | 10 000 malformed and random datagrams, directly and over UDP; live data continues |
| R5.3 | Two test browsers on live mock data: 95th-percentile delay and growth |
| R5.4 | Every command type to the mock modules; a silent mock gives "unconfirmed" at 500 ms; addresses learned |
| R5.5 | Two browsers compete for control; a stopped mock is shown offline |
| R5.6 | Record → replay → record again: same messages and order, timing error; commands during replay never sent |
| R5.7 | Gateway stopped and restarted during a run: mocks unaffected, new log, browsers live again |
| R5.8 | The dashboard core on the live gateway: every parameter pending → confirmed; refused and unconfirmed shown and reverted; buttons per state; info boxes; Restore defaults |
| R5.9 | The dashboard core on a replay: markers at their sample, CSV and PNG, fixed memory; trace on a live and a recorded session |
| R5.10–R5.12 | Native game tests and the virtual game board driven over contract frames |
| R5.13 | The single command on Windows and Linux in CI, plus the firmware builds |

The gateway, mocks and test browsers run in one thread (the browser's wait runs the gateway's
loop), so the tests are deterministic and need neither threads nor a real browser.

## Game board (zone game)

The team replaced the document's obstacle game with a **zone game** (contract 1.1.0,
`shared/contract/protocol.md` section 8): seven LED strips beside the tube mark six zones,
and the player holds the ball in the lit zone with a potentiometer that sets the blower.

Parts: ESP32 DevKit (30 pins), 7 × WS2812 strips of 8 LEDs (one strip per boundary, mounted
at increasing heights beside the tube), 2 push buttons, 10 kΩ potentiometer, TMB12A05 active
buzzer with a BC337, 470 µF capacitor. **Power: the laptop's USB**, like M3's board (CR-M1-04;
the blower supply's 5 V converter is not used). The LEDs run at about 25 % brightness and the
firmware lowers it whenever the lit LEDs would draw more than 300 mA (`GAME_LED_BUDGET_MA`).
Pins are set in `src/game/firmware/game_config.h`.

| ESP32 pin | Connected to |
|---|---|
| GPIO16 (RX2) | control board TX (game_in), common GND |
| GPIO17 (TX2) | control board RX (game_out) |
| GPIO34 | potentiometer wiper; ends to 3.3 V and GND |
| GPIO13, 12, 14, 27, 26, 25, 33 | DIN of the LED strips, **one pin each, from the top strip down** (the board as built) |
| GPIO32 / GPIO18 | buttons to GND (internal pull-ups); either starts a game |
| GPIO19 | 220 Ω → BC337 base; emitter GND; collector → buzzer (−); buzzer (+) → 5 V |
| 5 V (USB), GND | LED strips (470 µF across 5 V/GND), buzzer; all grounds common |

Each strip has its own data pin (`GAME_LED_PINS_TOP_FIRST`), so the strips are not chained and
the direction inside a strip does not matter. GPIO12 is a boot-strapping pin: if the board does
not start or cannot be flashed with the strips connected, move that strip to GPIO23 and change the
list. Without `GAME_LED_PINS_TOP_FIRST` the firmware drives one chain on `GAME_PIN_LED` instead
(`GAME_LED_TOP_FIRST`, `GAME_LED_SERPENTINE`). At power-up the strips light one by one from
bottom to top: that is the wiring check. By default the
usable range in `game_in` is split into six equal zones; set `GAME_FIXED_STRIPS 1` and the
measured strip heights in `GAME_STRIP_MM` once the strips are mounted. The 3.3 V data signal
usually drives 5 V WS2812s; if the strips flicker, add a 74AHCT125 buffer.

```
cd src/game
pio run -e esp32 -t upload          # game board, linked to the control board
pio run -e esp32_solo -t upload     # alone on the bench: simulated ball, shown at the strips' ends
pio device monitor                  # status line every second
```

With a CP2102 on GPIO16/17 (crossed, common GND) the computer plays the control board and
the rig: `build/modules/m5-gateway-dashboard-game/board_script --port COM5`. Turning the real knob moves a
simulated ball, so the real board is played without M3.

## Game rules (as built)

- Waiting: all strips dim. A button press starts a 3 s countdown (the strips fill up in amber).
- Playing: a random target zone is chosen; its lower and upper strips light green. The knob
  sets the bottom blower (`knob_pm` in `game_out`; M3 turns it into the blower command).
- The ball inside the zone fills the two strips in blue; **3 s without a break scores a point**
  and a new zone is chosen (never the same one twice in a row). Leaving the zone restarts the
  3 s. A small hysteresis (5 mm) keeps a ball on a strip from flickering in and out.
- A game is **60 s** of playing time; then the strips turn red and the final score stays.
  A button press after 1 s goes back to waiting.
- No fresh `game_in` for 200 ms, or an invalid height: paused, and the clocks stop; it resumes
  when data returns. `knob_pm` is 0 in every phase except playing, so the ball rests.

## Open points for the team

- **Contract freeze:** `shared/contract/protocol.md` v1.2.0 is *proposed for freeze*. All layouts except `game_out` are exactly M3's current ones. **M3 must adopt the 1.1.0 `game_out` (7 bytes) and fill `m1_fault_code`, `game_zone` and `game_in_zone` in status (1.2.0) and drive the blower from `knob_pm` in game mode** (protocol.md section 8).
- **Game board firmware:** builds in CI on Windows and Linux; not yet run on the board. First flash: check the strip order with the power-up test, then measure the strip heights.
- **Twin:** `cmake --build build --target twin` builds M4's browser twin (C++ to WebAssembly, needs clang and wasm-ld) in `build/m4_twin` and copies it to `build/web/twin/`; M4's files are not changed. The dashboard mounts it in its own error box (`mount`) and hands it every WebSocket frame as it is: the twin reads the contract's field names.

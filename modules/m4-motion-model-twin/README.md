# M4 — Motion Planning, Plant Model and Digital Twin

**Team:** Adem Erkiletlioğlu, Umutcan Çetin, Mustafa Yıldız, Mert Sefa Yavuz

**Stack:** Python 3.11+ (NumPy, SciPy), TypeScript (Three.js)

**Status:** implemented and tested stand-alone. R4.1–R4.5 and R4.7–R4.13 pass on Windows and
Linux; R4.6 is a rig-level requirement, rehearsed on synthetic data and verified once the rig's
characterization dataset exists.

Module 4 decides where the ball goes and models how it moves.

| Part | What it does | Runs on |
|---|---|---|
| Trajectory program | Turns the chosen mode and settings into target heights (hold, sine wave, asymmetric wave), refuses settings the ball cannot follow, adds feed-forward and the top-blower assist level, and sends `target_points` 30 times a second, 200 ms ahead | computer (Python) |
| Model fitting | Fits a physics model of the ball and the blowers to the characterization dataset with SciPy least squares and writes the model parameter file | computer (Python) |
| Model program | Predicts the ball's height from the measured blower speeds in `status` and sends it as `model_height` (the ghost ball) | computer (Python) |
| Digital twin | Shows the rig, the real ball and the ghost ball in 3D, inside the web application and as a stand-alone page that opens a session file | browser (TypeScript, Three.js) |

## Interface

- Inputs: `command` (from M5), `status` (from M3), characterization dataset (from M1, file),
  dimension sheet (from the rig, file), live data for the twin (from the M5 gateway, WebSocket).
- Outputs: `target_points` (to M3), `ack` and `model_height` (to M5), model parameter file (to
  M3), 3D view.
- Shared protocol: [shared/contract](../../shared/contract/). Until the contract is frozen, the
  field names M4 uses are defined in one place per language: `src/ultrasonik_m4/wire.py` and
  `twin/src/wire.ts`.

## Independent verification

Every part runs, is tested and is demonstrated without the other modules. Stand-ins replace
them (see [standins/](standins/)): a local receiver plays the control board, a command sender
plays the gateway, a synthetic dataset from known coefficients plays the characterization
dataset, and session files play the live rig. Ground truth: the closed-form target formulas and
the known coefficients (see [fixtures/](fixtures/)).

## Requirements

- Windows 10/11 or Linux (Ubuntu 22.04/24.04, Raspberry Pi OS)
- Python 3.11 or newer
- Node.js 22.12 or newer, for the twin (the Python programs work without it)

## Install (one command)

From the module folder (`modules/m4-motion-model-twin/`):

```
python scripts/install.py
```

It creates the virtual environment `.venv` in the module folder, installs the pinned Python
packages of `requirements.txt` and the pinned twin packages of `twin/package-lock.json`.

| Option | Effect |
|---|---|
| `--browser` | also downloads the Chromium build used by the twin's browser tests |
| `--no-twin` | skips the twin packages |

On Windows, use `py -3.13` (or another installed version, 3.11 or newer) instead of `python`
if `python` is not on the path.

## Test (one command)

```
python scripts/run_tests.py
```

It runs, in this order: lint and formatting (ruff), the Python tests (pytest), the twin unit
tests (Vitest), the twin type check and build, and the twin browser tests (Playwright). Then
it writes the test report: every requirement ID, its pass condition, the measured value and
the result, with plots.

- Report: `reports/<date>_<time>_<system>/test_report.md` (also `test_report.json` and the
  plots), copied to `reports/latest/`
- Exit code 0 when every step and every stand-alone requirement passed

| Option | Effect |
|---|---|
| `--profile full` | uses the durations of the documentation (10 min target stream, 5 min twin drawing, the whole session for the ghost ball); takes about 20 minutes. Default: `quick` |
| `--python-only` | skips the twin, for a computer without Node.js |
| `--browser-path PATH` | uses this Chrome or Chromium for the browser tests |
| `--rig-dataset FILE` | verifies R4.6 on the characterization dataset measured on the rig (without it R4.6 is reported as waiting for the rig, and only its rehearsal on synthetic data runs) |
| `--archive` | also stores the report in `reports/archive/`, which is kept in the repository |

The browser tests use Playwright's own Chromium (`python scripts/install.py --browser`). If it
is not downloaded, an installed Chrome, Chromium or Edge is used.

Continuous integration (`.github/workflows/m4-motion-model-twin.yml`) runs the same two
commands on `windows-latest` and `ubuntu-latest`, with Python 3.11 and 3.13, for every pull
request that changes this module, and keeps each report as an artifact.

## Demo with a scenario file

For a demo where someone else chooses the inputs without using a terminal. Everything they
change is in `demo/` (see `demo/README.md`): the scenario files (the commands and when they
are sent, the flight length) and the model parameter file of the demo.
Each save flies the scenario again on the synthetic rig.

Start once, in two terminals:

```
python scripts/run_scenario.py --watch --scenario demo/scenario_easy.toml
```
```
cd twin
npm run dev                                   # open http://127.0.0.1:5174/ and press "Scenario"
```

To switch to `demo/scenario_hard.toml` (or another file), stop with Ctrl+C and start again
with that file.

What each save shows:

- **Twin page:** the new flight (ball, ghost ball, target), opened again by itself within
  about 2 seconds.
- **Terminal of `run_scenario.py` and `data/scenario_result.txt`:** the answer to every
  command (accepted, or refused with the reason), the tracking error and the distance between
  the ghost ball and the ball.
- **A mistake in the file** (unknown setting, time outside the flight, broken TOML): a
  message naming the line; the last flight stays on the page.

Things worth changing:

| Change | Effect |
|---|---|
| A command's value, e.g. `frequency = 0.5` with `upper_amplitude = 400` | refused with the physical reason; the ball keeps the previous wave |
| `centre = 900` | refused: the wave would leave the usable range |
| `limits.bottom_max_rpm` in `demo/model_parameters.json`, e.g. 3300 | commands that were accepted are now refused (feasibility follows the model) |
| `hover_rpm` in `demo/model_parameters.json`, a few % off | the ghost ball drifts away from the ball; tracking gets worse |
| `model_file = "nothing.json"` | the built-in values are used, as the programs do (R4.8) |
| `fault_at_s = 40` (above the first `[[command]]`) | the control board reports a fault at 40 s: the twin shows FAULT and the ball drops |

The flight happens on the simulated rig, so the ball's behaviour does not change with the
model file; only what M4 believes (feed-forward, feasibility, ghost ball) does. The demo's
model file is separate from the programs' `data/model_parameters.json`.

## Run the programs

All commands are run from the module folder and work the same on Windows and Linux.

```
python scripts/make_demo_data.py         # synthetic dataset -> model fit -> synthetic session
python scripts/run_trajectory.py         # trajectory program (stop with Ctrl+C)
python scripts/run_model.py              # model program, the ghost ball (stop with Ctrl+C)
```

Stand-ins for the partner modules:

```
python scripts/local_receiver.py --log targets.jsonl   # plays the control board, logs target_points
python scripts/send_command.py mode sine               # plays the gateway: one command, prints the ack
python scripts/send_command.py frequency 0.2
python scripts/send_command.py upper_amplitude 120
```

Model fitting on its own:

```
python scripts/make_synthetic_dataset.py                       # writes data/synthetic_dataset.csv
python scripts/fit_model.py --dataset data/synthetic_dataset.csv
```

When the characterization dataset of the rig is available, pass its path to `--dataset`.
Every third run with a ball is kept back from the fit and used to check the prediction
(`--holdout 0` uses every run).

Every program takes `--config FILE` (default `config/m4.toml`) and `--help`. The trajectory
and model programs ask the operating system for a higher priority, so they are woken on time
even when the computer is busy (on Linux this needs administrator rights; without them they
run at normal priority and say so in their log). `--normal-priority` turns this off.

### Twin

```
cd twin
npm run dev
```

Then open the address it prints. The page opens a session file (choose it, drop it on the
page) or the scenario flight ("Scenario"). `twin/public/sample_session.jsonl` is a short
example that ends with a fault on purpose (it shows the fault display, R4.12); open it with
"Open session file" (a copy is in `demo/sessions/`). Address options:

| Address | Effect |
|---|---|
| `?session=sample_session.jsonl` | loads a session file from the same server |
| `&t=12&speed=2&paused=1` | start position (s), playback speed, start paused |
| `?ws=ws://HOST:PORT/PATH` | live data from a gateway (the page only listens) |
| `&antialias=0` | cheaper drawing on a slow computer |
| `&fps=30` | at most 30 pictures a second, so a computer without a graphics card keeps up with the live data |

Inside the web application the twin is mounted into a panel and handed every live message:

```ts
import { mountTwin } from './twin/src';

const twin = mountTwin(document.getElementById('twin-panel')!, {
  config: { maxFrameRate: 0 }, // 0: one picture per animation frame; 30 on a slow computer
});
socket.addEventListener('message', (event) => twin.push(JSON.parse(event.data)));
```

`mountTwin` is the twin's own error boundary: it never throws into the page. If the 3D view
cannot start or fails later, the panel shows a message and the rest of the page keeps
working. The twin only reads data: its handle has no method that sends anything, and its code
imports nothing from outside the twin except Three.js.

## Configuration

`config/m4.toml` holds every address, port, rate and limit the programs use. Paths in it are
relative to the module folder.

| Setting | Value |
|---|---|
| Trajectory program listens on | 5006 (`command`) |
| Model program listens on | 5007 (`status`) |
| Control board (destination of `target_points`) | 5005 |
| Gateway (destination of `ack` and `model_height`) | 5010 |
| Target messages | 30 per second, 200 ms ahead |
| Ghost-ball reset gap | 100 mm |

## Messages

| Direction | Message | From / to | Rate |
|---|---|---|---|
| in | `command`: mode, centre, upper and lower amplitude, frequency, rise-to-fall ratio, top-blower assist | gateway (M5) | on change |
| in | `status`: state, mode, target, height used, blower speeds and power | control board (M3) | 30 Hz |
| out | `target_points`: time-stamped targets up to 200 ms ahead, bottom-blower feed-forward (extra rpm above the hover speed), top-blower assist level | control board (M3) | 30 Hz |
| out | `ack`: result, applied value or reason | gateway (M5) | per command |
| out | `model_height`: height the plant model predicts | gateway (M5) | 30 Hz |

JSON over UDP, one message per datagram, each with `type`, `src`, `session` and `t`. Units:
height in mm, blower speed in rpm, power in per mille, time in ms. M4 sends nothing that
concerns the safety limits.

## Files handed over

| File | From / to | Format |
|---|---|---|
| Characterization dataset | from M1 | CSV with the columns `run, test, t_ms, bottom_wanted_rpm, bottom_rpm, top_power, height_mm` (see `src/ultrasonik_m4/dataset.py`) |
| Model parameter file | to M3 (and the M4 programs) | JSON written by `scripts/fit_model.py` (see `src/ultrasonik_m4/model_file.py`) |
| Dimension sheet | from the rig | `twin/src/dimension_sheet.json`: every size the twin draws; design values until the measured sheet exists |
| Session file | from the gateway | JSON lines, one message per line with the gateway's receive time `rx` |

## Requirements and their tests

| ID | Requirement | Test |
|---|---|---|
| R4.1 | Targets match their formulas (0.1 mm) | `tests/test_r4_01_formulas.py` |
| R4.2 | No jump on a setting change (2 mm, no velocity step, phase kept) | `tests/test_r4_02_setting_changes.py` |
| R4.3 | Impossible settings refused with a reason | `tests/test_r4_03_refusals.py` |
| R4.4 | 30 messages a second, 200 ms ahead, no gap above 50 ms | `tests/test_r4_04_target_stream.py` |
| R4.5 | Fit recovers known coefficients (10 %) | `tests/test_r4_05_fitting.py` |
| R4.6 | Fitted model predicts the rig (5 cm RMS over 2 s), rig level | `tests/test_r4_06_prediction.py` (with `--rig-dataset`; always rehearsed on synthetic data) |
| R4.7 | Feed-forward reduces the tracking error | `tests/test_r4_07_feed_forward.py` |
| R4.8 | Programs run without a model file | `tests/test_r4_08_missing_model_file.py` |
| R4.9 | Ghost ball equals the offline result (1 mm, 30 Hz) | `tests/test_r4_09_ghost_ball.py` |
| R4.10 | Scene sizes match the dimension sheet (1 mm) | `twin/tests/unit/scene.test.ts` |
| R4.11 | Twin draws smoothly (95th percentile at most 40 ms, under 50 draw calls) | `twin/tests/browser/twin.spec.ts` |
| R4.12 | Twin never sends a command, shows every state, reconnects within 3 s | `twin/tests/unit/readonly.test.ts`, `twin/tests/unit/live.test.ts`, `twin/tests/browser/twin.spec.ts` |
| R4.13 | Runs alone on Windows and Linux with one test command | `scripts/run_tests.py`, CI |

## Layout

```
modules/m4-motion-model-twin/
  config/m4.toml          addresses, ports, rates and limits
  requirements.txt        pinned Python packages
  scripts/                entry points (install, tests, programs, stand-ins, data)
  src/ultrasonik_m4/      Python package: wire layer, model, fit, trajectory, ghost ball, programs
  tests/                  Python tests, one file per requirement
  twin/                   digital twin (TypeScript, Three.js) with its unit and browser tests
  standins/               where each stand-in lives
  fixtures/               how the test inputs are made
  data/                   made by the scripts (not kept in the repository)
  reports/                made by run_tests.py; reports/archive/ is kept in the repository
```

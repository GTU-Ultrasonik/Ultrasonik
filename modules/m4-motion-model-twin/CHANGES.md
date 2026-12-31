# Changes: the real rig in the dashboard and the twin (December 2026)

The control board of the rig has no Wi-Fi. `scripts/rig/start_rig.sh telefon` lets the phone move the
ball; the ghost ball, the names of the faults and fast waves were still missing on the rig. The board's
firmware and the contract are unchanged.

- **`m4 board`** takes the board's place in the network over its USB cable (README, "On the rig"). It
  never starts the motor.
- **`scripts/rig/start_rig.sh panel`** starts the camera, the recording, the gateway and M4 together and
  opens the dashboard. The hand (no argument) and the phone (`telefon`) work as before.
- **Waves on the rig may be three times as fast,** 300 mm/s, because M3 now moves its target that fast
  with the cap on the tube. The contract's start values, 150 mm at 0.2 Hz, are accepted.
- **The ghost ball** keeps its thirty heights a second although the board reports ten times over USB, and
  it lies on the grille with the ball until the ball lifts. Before, it rose too early: with the cap the ball
  lifts at a higher throttle than the one that carries it.
- **Both twins show the motor's power** in per cent. The rig's motor has no speed signal; its `rpm` field
  carries the throttle.

Tested without the rig: M3's real firmware and M1's real controller, compiled for Linux behind a simulated
USB cable, with a ball that follows the fitted model. From the real dashboard: hold, sine, asymmetric wave,
Stop, a covered camera, the emergency stop, the control board switched off and on, M4 and the gateway
stopped in flight, all of it started with `start_rig.sh panel`. A sine of 150 mm at 0.2 Hz moves the
simulated ball by about 140 mm. The hand and the phone were flown there too. **Not flown yet:** the same on
the real rig.

---

# Changes: the model of the real rig (December 2026)

Until now the model was fitted to synthetic data. Now it comes from the flights of the rig with the
brushless motor and the cap on the tube. No message and no other module is changed.

- **`m4 rig-log`** turns the logs that `scripts/rig/start_rig.sh` saves into the dataset for `m4 fit`.
- **Two new numbers in the model.** `throttle_gain`: 1 % more throttle gives about 0.4 % more air on the
  rig, not 1 %. `moving_loss_at_1_m_s`: a moving ball gets less air, 7 % at 1 m/s; it fills most of the
  tube and probably pushes the air like a piston. For one day the model had a gain that grew with the
  height instead (`throttle_gain_per_m`); it described the flights less well.
- **R4.6 is measured on the real rig:** 20.9 mm where 50 mm are allowed, on 84 runs kept back of 253
  (`reports/archive/2026-12-31_rig_model`). The test flies these runs again in every CI run.
- **`config/rig_model.json`** is the model that `m4 trajectory` and `m4 model` use. `m4 fit` writes to
  `data/model_parameters.json` as before, so a fit of synthetic data no longer takes its place.
- **The ghost ball** learns the slow drift of the throttle that carries the ball, and takes the throttle
  between two messages as a straight line. On the six recorded flights it is 14.6 mm off and never has
  to start again; with the model and the steps of the day before it was 28.8 mm.
- **Two errors of the measurement repaired:** the start velocity of a prediction was corrected only once
  and not until it settles, and two lines of a log with the same rounded time moved the ones after them.

---

# Changes: the hand in the twin (December 2026)

Hand mode (M2) moves the ball to the height of a hand beside the tube. So far only M2's own window
showed the hand; the twin showed a ball that moved for no visible reason. No other module and no message
is changed: M2 already sends the hand's height, and the gateway passes it on.

- **Both twins draw the hand** at the height that M2 measured, its way behind the ball, and its height
  next to the target's. A lost hand fades where it was seen last; no motion is made up. The hand is made
  from code (`twin/hand.hpp`), there is no model file.
- **`demo/5_hand.toml` and `[[hand]]` blocks in scenario files:** the hand tracking without a camera. The
  stand-in sends its heights as M2 does (`src/hand.cpp` there), and `m4 scenario` prints how far the ball
  is behind the hand.
- **Streams of commands** (the hand sends up to ten heights a second, the phone app sixty) are one line
  below the flight, not a tick for each.
- **Commands of M2 and M5 with the same number** are kept apart in the twin: both count from 1, and the
  second answer was dropped before.
- The phone app does not draw the hand: its slider stands there.

Measured (`reports/test_report.md`): the ball follows the simulated hand 0.5 s later, 15 mm beside its way;
the twin shows the hand within 0.2 mm of the measured height. Not run: a real hand on the rig.

---

# Changes: M4 in C++ (December 2026)

Everything in M4 is C++17 now: the Python programs became `m4`, the browser twin (TypeScript, Three.js)
became the desktop program `m4_twin` and a WebAssembly version for a web page. How M4 plans, fits and
predicts stays the same; the messages and files now follow the shared contract 1.2.0.

| Before | Now |
|---|---|
| `python scripts/install.py`, `npm ci` | not needed |
| `python scripts/run_tests.py`, `npm test` | `cmake --workflow --preset default` |
| `run_trajectory.py`, `run_model.py` | `m4 trajectory`, `m4 model` |
| `fit_model.py`, `make_demo_data.py` | `m4 fit`, `m4 demo-data` |
| `run_scenario.py --watch --scenario FILE` | `m4 scenario FILE --watch` |
| `send_command.py`, `local_receiver.py` | `m4 send`, `m4 receive` |
| `npm run dev` and the page's "Scenario" button | `m4_twin` |

- **M4 builds on its own**, from this folder. The contract's C library, written by M5, is copied into
  `contract/` until `shared/contract/c` is on `main`.
- **The fit no longer needs SciPy.** The start velocity of a run changes only that run's heights, so
  the equations of the least-squares fit are almost empty; eliminating the velocities leaves a 4 x 4
  system. Same coefficients as SciPy to seven digits.
- **Waiting for commands:** the trajectory program sleeps on its socket until a command or the next
  message is due, instead of looking every few milliseconds.
- **Contract 1.2.0:** field names, parameter names and units, ack reasons, session log, dataset and
  model file are the contract's. New: `ff_enable`; a repeated command is answered again but not carried
  out twice; `target_points` also go to the gateway; the programs take messages from other devices, not
  only from this computer. The start values are the contract's (150 mm, 0.2 Hz, ratio 0.5), and the
  demo scenarios stay inside its ranges (a rise-to-fall ratio above 1 is refused now).
- **The twin is a window of its own, and a web version of it** (`m4_twin_web`: `twin.js`, `twin.wasm`)
  fits the box in M5's dashboard. Both draw the rig with reflections, glass, shadows and wood from the
  same code. The ball is white now, as the real one; the target ring is orange.
  Section 7 of the documentation (Three.js) has to be changed.
- **New look for both twins:** a photographer's studio with soft shadows, and the flight of the last
  seconds hanging behind the ball like a picture taken with a flashing lamp. Few texts, no boxes; the
  whole flight with its commands is the line at the lower border. One font (Helvetica, as TeX Gyre Heros, kept in
  `twin/fonts`).
- **Left out:** the plots of the test report, the JSON copy of the report, and the script that made the
  example session (the file is kept: `demo/sessions/sample_with_fault.jsonl`).

---

# Changes: demo with a scenario file (December 2026)

Only an addition for the demo. The existing programs, model, fitting, ghost ball and tests
are unchanged; no other module and no message is affected.

*Why:* in the demo a visitor chooses the inputs by editing a file, with nothing typed in a
terminal, and sees the result in the twin.

## Scenario files and `run_scenario.py`

- **`demo/scenario_*.toml`**: `scenario_easy.toml` (60 s, 9 commands, 1 refused),
  `scenario_hard.toml` (120 s, every mode, 5 refused), `scenario_game.toml` (game mode on
  and off), `scenario_blank.toml` (no commands, for writing your own). TOML with comments:
  flight length, model parameter file, camera noise, optional `fault_at_s`, and the
  gateway's commands with their times.
- **`demo/model_parameters.json`**: the demo's model (a fit of synthetic data), separate
  from the programs' `data/model_parameters.json`.
- **`src/ultrasonik_m4/scenario.py`**: reads and checks a scenario file (unknown keys and
  settings, times outside the flight, flight-wide keys written inside a command and broken
  TOML give a message naming the line), flies it with the existing closed-loop simulation on
  the synthetic rig, and writes a plain-text result: the answer to every command, the
  tracking error and the ghost ball vs the ball (before a fault, if there is one).
- **`scripts/run_scenario.py [--scenario FILE] [--watch]`**: writes
  `twin/public/scenario_session.jsonl`, `demo/sessions/last_scenario.jsonl` and
  `data/scenario_result.txt`; with `--watch` it flies again whenever the scenario file or
  its model file is saved. A missing or broken model file falls back to the built-in values,
  as in the programs (R4.8).
- **`simulation.simulate_closed_loop(..., record_commands=False)`**: new optional argument.
  When on, every decision is kept (`SimulationResult.decisions`) and each change's `command`
  and `ack` are written into the session. Off by default: existing sessions and tests are
  unchanged.
- **`tests/test_scenario.py`**: file checks, command order, answers, session content, fault,
  the script, and that every shipped scenario loads and refuses what its comments say.
- **`.gitignore`**: the generated scenario sessions.

## Twin page

Only `twin/index.html` and `twin/src/main.ts`; the twin library is unchanged.

- **"Scenario" button**: opens `scenario_session.jsonl` and checks it every 1.5 s, opening it
  again when it changed. Each check is a plain GET (with a changing query so the browser
  cache does not answer), so R4.12's read-only check still holds. A missing file gives
  "No scenario flown yet" (the development server answers a missing file with its own
  page, which is recognised).
- **`&follow=1`** does the same for `?session=FILE`.
- **The "Sample session" button is removed**: that example ends with a fault on purpose (to
  show the fault display, R4.12) and was mistaken for the scenario. The file stays (the
  tests use it) and opens with "Open session file".
- Browser tests: "a followed session file is opened again when it changes", "the Scenario
  button opens the scenario flight and follows it"; the 7.5 test opens the sample with the
  file dialog instead of the removed button.

## Documentation

- **`demo/README.md`**: what is in `demo/` and how to start the demo.
- **`demo/sessions/sample_with_fault.jsonl`**: a copy of the twin's sample session, to open
  with "Open session file" next to the other demo files.
- **README**: section "Demo with a scenario file"; the twin section no longer mentions the
  sample button.

# Changes: critical fixes (December 2026)

Fixes that matter once real rig data arrive. The structure of the code (model functions,
module layout, names) is unchanged; no other module and no message is affected.

## Camera delay

- New `[model] camera_delay_ms` in `config/m4.toml` (0 until M2 measures it).
  `fit_model(..., camera_delay_s=...)` and `prediction_error_rms(..., camera_delay_s=...)`
  move the heights back by that delay before fitting (`dataset.shift_for_delay`);
  `scripts/fit_model.py` passes it and prints it.
- *Why:* M2's heights arrive late (camera and filter). Left in, the delay hides in the
  coefficients: with 40 ms, `tau_top_s` comes out 21 % off while the fit error stays small;
  undone, every coefficient is within 1 %.
- Tests (`tests/test_r4_05_fitting.py`): a 40 ms delay is undone; the setting is read in
  seconds and checked.

## How far the fit can be trusted

- **Standard errors and correlations.** The ball fit computes the covariance from the
  Jacobian at the solution and reports each coefficient's relative standard error and the
  correlation of every pair (`FitResult.relative_error`, `FitResult.correlation`, also in
  `summary()` and so in the model parameter file). A correlation above 0.95 adds a note.
  *Why:* the RMS error alone cannot show that the data fail to tell two coefficients apart.
- **Does the rig follow the model?** The measurement noise is estimated from the data
  (`height_noise_mm`, second differences); `FitResult.mismatch_ratio` = fit error / noise.
  Above 2 a note says the rig does not follow the model well. *Why:* synthetic data are made
  by the model itself, so a wrong model shape was never visible.
- **Start velocity of every run is fitted** (one extra unknown per run, started at the
  steady velocity of the first speed). *Why:* the rig's runs need not start at a steady
  speed.
- `scripts/fit_model.py` prints each coefficient's standard error and the noise ratio.
- Tests: a rig whose hover speed drifts 1 % between runs makes the fit report the mismatch
  (ratio about 20, against about 1.1 on matching data); standard errors and correlations are
  reported.

## Ghost ball (`ghost.py`)

- **Velocity at a restart.** A restart (Start, gap above 10 cm, silence) takes the ball's
  velocity from a straight-line fit through the measured heights of the last 150 ms
  (`velocity_from_heights`; at least 3 heights, otherwise 0). Before, it always started at
  rest. After a restart in the middle of a wave the error was 16 mm; now 2.7 mm.
- **Top power held between messages**, as the fit and the simulator do (before, the ghost
  ball ramped it linearly: the model was fitted with one assumption and used with another).
- **Top-blower effect kept at a restart** when a prediction is running.
- Tests (`tests/test_r4_09_ghost_ball.py`): R4.9 compares the program with the offline
  computation, but both use the same predictor. New: the ghost ball against the true
  (simulated) ball, within 2 mm in hold, sine and asymmetric modes, and within 5 mm right
  after forced restarts in the middle of a wave; `velocity_from_heights`.
- Regenerated: `twin/public/sample_session.jsonl` and its copy
  `demo/sessions/sample_with_fault.jsonl` (the ghost-ball heights changed).

## Programs (`programs.py`)

- **Unexpected errors no longer stop the programs.** A command whose handling raises is
  refused with `internal error: <type>` (the `ack` still goes out); a target message that
  raises is skipped (M3 keeps its targets); a `status` that makes the ghost ball raise is
  skipped. Each is logged with its traceback and counted (`internal_errors`).
- Tests: `tests/test_programs.py`, the three error cases.

# Changes: the twin shows commands and their answers (December 2026)

*Why:* in the demo a command changed the ball, but nothing on the twin said so. The
gateway logs every `command` and the trajectory program's `ack`; the twin now shows them.
It still sends nothing (R4.12).

- **`twin/src/wire.ts`**: reads `command` (param, value, req) and `ack` (result, applied
  value or reason). `TYPE_COMMAND` is the only place in the twin that names the command type.
- **`twin/src/store.ts`**: keeps the commands in order of arrival and joins each answer by
  its request number; `RigView.commands` lists the latest five up to the moment shown.
- **`twin/src/hud.ts`**: a *Commands* list at the bottom right (green: applied, red: refused
  with the reason) and, for 3 s after a command, a note in the middle of the view.
- **Tests**: `readonly.test.ts` no longer forbids the word `command` everywhere; it now
  checks that it appears only once, as the constant in `wire.ts`, and that `wire.ts` builds
  no message. Every other "cannot send" rule is unchanged. New unit tests for reading and
  listing commands, and a browser test with a small session of two commands (one applied,
  one refused).

# Changes: a brighter twin and a close-up view (December 2026)

*Why:* on a projector the rig looked small and dark: the tube is 1 m tall and 4 cm wide, so
in the whole-rig view the ball is a few pixels. Only colours, text sizes and the camera
change; every size of the rig is still the dimension sheet's (R4.10).

- **Close-up** (`twin/src/twin.ts`, `setCloseUp`): the camera moves near the tube and follows
  the ball up and down (the target when there is no ball). The stand-alone page opens in the
  close-up; the new button in the bar switches to the whole rig and back, and `?view=rig`
  opens the whole rig. `setCloseUp` only moves the camera; `readonly.test.ts` lists it among
  the twin's methods.
- **Colours** (`scene.ts`, `twin.ts`, `page.css`): navy background instead of near-black,
  brighter light, a more visible tube, a glowing ball and ghost ball, a thicker target ring.
- **Text** (`hud.ts`, `page.css`): larger values, chips, commands list and note.

# Changes: a timeline of commands and a height gauge (December 2026)

- **Commands as a timeline** (`store.ts`, `hud.ts`): the list now runs oldest first, with
  the time of each command, a line marking the moment shown, and below it the next three
  commands of a recorded session (dimmed, *upcoming*). Live data has no upcoming commands.
  The note about a new command moved to the top of the view so it covers nothing.
- **Height gauge** (`hud.ts`): a strip on the left with the whole tube (0–100 cm, the usable
  part shaded) and the ball, the ghost ball and the target on it. The close-up shows the
  detail; the gauge shows where in the tube it is. The tube itself is not shortened: the rig
  is drawn to scale (R4.10).
- **Small windows** (`hud.ts`): the commands list never grows over the note at the top (the
  oldest rows are cut first), a refusal reason takes at most two lines in the list (the
  note shows all of it), times past 100 s stay on one line, and in a small panel (the twin
  inside the dashboard) the list and the gauge are left out.
- **Speed of the close-up** (`scene.ts`): close up, the rig covers most of the window, and
  without a graphics card the detailed (PBR) shading doubled the frame time (R4.11: 95th
  percentile 33 ms against 17 ms for the whole rig). The rig now uses simple Lambert shading
  and draws the tube as two transparent layers instead of four: 16.8 ms in the close-up.

# Changes: the zone game of contract 1.1.0 (December 2026)

*Why:* M5 replaced the obstacle game with the zone game (PR #57, contract 1.1.0). Seven LED
strips beside the tube mark six zones; the game board lights the two around a target zone,
and the player holds the ball there with a potentiometer that sets the bottom blower
directly. The trajectory program needs no change: in game mode it already stops its wave,
and M3 now ignores its targets while the game is played.

- **Status fields** (`wire.py`, `twin/src/wire.ts`): `game_zone` (0 = lowest) and
  `game_in_zone`, read and written when present. **Provisional names:** the contract's
  status message does not carry them yet; M3 and M5 have to agree on them. Without them the
  twin shows the phase and score only.
- **Demo flights** (`zone_game.py`, `simulation.py`, `scenario.py`): with `play_game`
  (on for scenario files), game mode plays the zone game: the game board's rules (countdown
  3 s, 3 s in the zone scores, 60 s game, 5 mm hysteresis) and a simulated player on the
  potentiometer (sees the ball 0.3 s late, turns the knob at a limited speed, shaky hand).
  Outside `playing` the knob is 0 and the ball rests on the grille. The status has no
  target in game mode. Tracking errors leave out game mode and the climb back after it.
  Off by default: the tests and sample sessions are unchanged.
- **Twin** (`scene.ts`, `store.ts`, `hud.ts`): the 7 x 8 LED display of the obstacle game is
  replaced by seven strips of eight LEDs on a wooden board beside the tube (right side), at
  the zone boundaries; the lowest and highest are level with the ends of the tube, so the
  six zones split the whole tube. Colours as on the game board: dimmed outside the game,
  orange in the countdown, the two target strips green (blue while the ball is in the zone),
  red when the game is over. The height gauge shows the target zone as a band; the values
  show phase, score and zone.
- **Dimension sheet** (R4.10): the board now stands beside the tube
  (`column.distance_beside_axis` instead of `column.distance_behind_axis`, 160 x 18 mm); the
  LED entries describe the strips. Design values until the rig is measured.
- **Tests**: `tests/test_zone_game.py` (rules, a flight with the game, status fields); the
  scene and store tests for the strips and the zone.

# Changes: demo tour and command guide (December 2026)

- **`demo/1_waves.toml` … `4_fault.toml`**: four short scenarios, each showing one thing:
  every mode with smooth changes; five refusals with their reasons and the top blower making
  a refused command possible; the zone game; a fault. The older `scenario_*.toml` files stay.
- **`demo/COMMANDS.md`**: how to write a command, every setting with its range and start
  value, when a change takes effect, every reason for a refusal, and the mistakes that stop a
  file from being flown, with the messages the terminal prints.
- **`scenario_blank.toml`**: `top_assist` is 0 to 1000 (it said 0 to 3).
- **Tests**: the new files are loaded, and `2_refusals.toml` refuses exactly what its
  comments and COMMANDS.md say.

- **Strip heights** (`dimension_sheet.json`, `zone_game.py`): the strips mark M5's game
  range, 10 cm inside each end of the tube (100 and 900 mm); the six zones are 13.3 cm each.

- **Live twin test under load** (`twin/tests/browser/twin.spec.ts`, `tests/support/mock-gateway.ts`):
  the R4.12 live test compared the drawn ball with the ideal wave. On a busy computer the
  stand-in gateway's own timer runs late, the samples arrive more than 100 ms apart, and the
  twin rightly holds the last one instead of drawing motion it has not received; the test then
  failed by a few millimetres. It now checks the ball against the samples the stand-in really
  sent: on the line between them, or held at the last one while the next is late.

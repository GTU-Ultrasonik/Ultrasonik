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

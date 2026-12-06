# Demo inputs

Everything a visitor changes during the demo is in this folder. Save a file and the flight
is flown again; nothing has to be typed in a terminal.

How to write commands, every setting and every reason for a refusal: **`COMMANDS.md`**.

| File | What it sets |
|---|---|
| `1_waves.toml` | every mode; every change accepted and joined without a jump |
| `2_refusals.toml` | five refusals with their reasons; the top blower makes a refused command possible |
| `3_game.toml` | the zone game with a simulated player: countdown, scoring, game over, wave again |
| `4_fault.toml` | a fault of the control board: the ball falls, the twin shows FAULT |
| `scenario_easy.toml` | 60 s flight, 9 commands, 1 refused |
| `scenario_hard.toml` | 120 s flight, every mode, 29 commands, 5 refused |
| `scenario_game.toml` | 70 s flight: the zone game on and off, with a simulated player; M4 keeps the settings sent during the game |
| `scenario_blank.toml` | no commands: for writing your own |
| `model_parameters.json` | the model M4 believes in (trajectory checks, feed-forward, ghost ball) |
| `sessions/last_scenario.jsonl` | the last flight of `run_scenario.py` (the one "Scenario" shows) |
| `sessions/sample_with_fault.jsonl` | a short fixed example: idle, launch, hold, sine and a fault at the end |

The files in `sessions/` open on the twin page with "Open session file" (or drop one on the
page). A file opened this way is shown as it is; press "Scenario" to go back to the scenario
that follows every save.

Start once (from the module folder):

```
python scripts/run_scenario.py --watch --scenario demo/1_waves.toml
cd twin  then  npm run dev        # open http://127.0.0.1:5174/ and press "Scenario"
```

To switch scenario, stop with Ctrl+C and start again with the other file. More scenarios can
be added next to these; the format is explained in `COMMANDS.md`.

`model_parameters.json` is a copy of a fit of synthetic data. The trajectory and model
programs use their own file (`data/model_parameters.json`, made by `scripts/fit_model.py`);
changing this one affects only the demo flights. The ball itself flies on the simulated rig,
so it does not change with this file; what changes is what M4 believes: which commands are
accepted, the feed-forward and the ghost ball.
